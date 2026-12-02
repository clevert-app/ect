#include "ect_jpeg.h"
#include "lib/extras/include_jpeglib.h"
#include "lib/jpegli/bitstream.h"
#include "lib/jpegli/encode.h"
#include "lib/jxl/base/exif.h"
#include <algorithm>
#include <climits>
#include <csetjmp>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace jpegli {
void ZigZagShuffleBlocks(j_compress_ptr cinfo); // Defined in jpegli/encode.cc
} // namespace jpegli

namespace {

using Scans = std::vector<jpeg_scan_info>;

jpeg_scan_info MakeScan(int component, int ss, int se, int ah, int al) {
  return {1, {component}, ss, se, ah, al};
}

// AC scan boundaries in zigzag order.
constexpr int kBandEnds[] = {0, 1, 2, 3, 5, 8, 12, 16, 20, 28, 40, 63};
constexpr int kNumBandEnds = std::size(kBandEnds);
constexpr int kMaxDepth = 4;
constexpr unsigned kSampleWidth = 32;
constexpr unsigned kSampleRun = 16;

// Measured AC scan costs for one component.
struct ScanCosts {
  // A zero cost denotes a band that was not probed.
  size_t initial_cost[kMaxDepth + 1][kNumBandEnds][kNumBandEnds] = {};
  size_t refine_cost[kMaxDepth + 1][kNumBandEnds][kNumBandEnds] = {};

  void Choose(int component, Scans *scans) const {
    // The full search table is about 17 KiB. Keep it off the stack.
    auto plans = std::make_unique<PlanTable>();
    // Every adjacent band has an initial cost at every depth. Thus all
    // subplans have a finite cost by the time we consider merging them.
    for (int bit = kMaxDepth; bit >= 0; --bit) {
      for (int first = kNumBandEnds - 2; first >= 0; --first) {
        for (int last = first + 1; last < kNumBandEnds; ++last) {
          Plan &best = plans->band[bit][first][last];
          size_t initial = initial_cost[bit][first][last];
          if (initial != 0) {
            best = {initial, bit, bit, Decision::kInitial};
          }
          size_t refine = refine_cost[bit][first][last];
          if (refine != 0 && bit < kMaxDepth) {
            const Plan &coarse = plans->band[bit + 1][first][last];
            // jpegli schedules refinement scratch space by the initial depth
            // of the first frequency. Merge only if it is deepest.
            if (coarse.first_depth == coarse.max_initial_depth &&
                coarse.cost + refine < best.cost) {
              best = {coarse.cost + refine, coarse.first_depth, coarse.max_initial_depth,
                      Decision::kRefine};
            }
          }
          for (int split = first + 1; split < last; ++split) {
            const Plan &left = plans->band[bit][first][split];
            const Plan &right = plans->band[bit][split][last];
            if (left.cost + right.cost < best.cost) {
              best = {left.cost + right.cost, left.first_depth,
                      std::max(left.max_initial_depth, right.max_initial_depth), Decision::kSplit,
                      split};
            }
          }
        }
      }
    }
    // Build the scan list once, after choosing the cheapest plan.
    AppendScans(*plans, component, 0, 0, kNumBandEnds - 1, scans);
  }

private:
  enum class Decision { kInitial, kRefine, kSplit };

  struct Plan {
    uint64_t cost = UINT64_MAX;
    int first_depth = 0;
    int max_initial_depth = 0;
    Decision decision = Decision::kInitial;
    int split = 0;
  };

  struct PlanTable {
    Plan band[kMaxDepth + 1][kNumBandEnds][kNumBandEnds];
  };

  static void AppendScans(const PlanTable &plans, int component, int bit, int first, int last,
                          Scans *scans) {
    const Plan &plan = plans.band[bit][first][last];
    JXL_DASSERT(plan.cost != UINT64_MAX);
    const int ss = kBandEnds[first] + 1;
    const int se = kBandEnds[last];
    switch (plan.decision) {
    case Decision::kInitial:
      scans->push_back(MakeScan(component, ss, se, 0, bit));
      break;
    case Decision::kRefine:
      AppendScans(plans, component, bit + 1, first, last, scans);
      scans->push_back(MakeScan(component, ss, se, bit + 1, bit));
      break;
    case Decision::kSplit:
      AppendScans(plans, component, bit, first, plan.split, scans);
      AppendScans(plans, component, bit, plan.split, last, scans);
      break;
    }
  }
};

size_t RewindOutput(j_compress_ptr cinfo, uint8_t *output, size_t offset) {
  jpeg_destination_mgr *dest = cinfo->dest;
  size_t bytes = dest->next_output_byte - (output + offset);
  dest->free_in_buffer += bytes;
  dest->next_output_byte = output + offset;
  return bytes;
}

void EstimateScanCosts(j_compress_ptr cinfo, const size_t *original_blocks, ScanCosts *costs) {
  jpeg_comp_master *m = cinfo->master;
  jpegli::ZigZagShuffleBlocks(cinfo);
  // Probe images use identical dimensions for every component. Reuse one
  // scratch buffer across all scans, including alternative scans of a band.
  const size_t blocks =
      size_t(cinfo->comp_info[0].width_in_blocks) * cinfo->comp_info[0].height_in_blocks;
  const size_t capacity = blocks * (DCTSIZE2 + 2) + 1;
  m->token_arrays = jpegli::Allocate<jpegli::TokenArray>(cinfo, 1, JPOOL_IMAGE);
  auto &array = m->token_arrays[0];
  array.tokens = jpegli::Allocate<jpegli::Token>(cinfo, capacity, JPOOL_IMAGE);
  auto *refs = jpegli::Allocate<jpegli::RefToken>(cinfo, capacity, JPOOL_IMAGE);
  auto *refbits = jpegli::Allocate<uint8_t>(cinfo, capacity, JPOOL_IMAGE);
  m->ac_ctx_offset[0] = 0;
  cinfo->num_scans = 1;
  auto measure = [&](const jpeg_scan_info &scan) -> size_t {
    auto &info = m->scan_token_info[0];
    info = {};
    cinfo->scan_info = &scan;
    array.num_tokens = 0;
    m->num_tokens = capacity;
    m->next_token = array.tokens;
    m->next_refinement_token = refs;
    m->next_refinement_bit = refbits;
    jpegli::TokenizeScan(cinfo, 0, 0, &info);
    jpegli::Histogram hist;
    jpegli::BuildHistograms(cinfo, &hist);
    JHUFF_TBL huff{};
    BuildJpegHuffmanTable(hist, &huff); // Uses the overload in Histogram's namespace.
    // Count coded bits directly from jpegli's histogram. Byte stuffing is
    // order-dependent and is measured on the selected full-image scans.
    size_t bits = m->next_refinement_bit - refbits;
    size_t symbols = 0;
    for (size_t len = 1; len <= jpegli::kJpegHuffmanMaxBitLength; ++len) {
      for (int i = 0; i < huff.bits[len]; ++i) {
        const int s = huff.huffval[symbols++];
        bits += hist.count[s] * (len + jpegli::kNumExtraBits[s]);
      }
    }
    const size_t header = 10 + 4 + 17 + symbols; // noninterleaved SOS + DHT
    const size_t total = original_blocks[scan.component_index[0]];
    // Pad to a byte once for the full scan, not once per sample.
    return header + jxl::DivCeil(uint64_t(bits) * total, 8 * blocks);
  };
  // Measure each candidate band directly into the search table.
  for (int i = 0; i < kNumBandEnds - 1; ++i) {
    for (int j = i + 1; j < kNumBandEnds; ++j) {
      // Also probe the union of two adjacent bands so an interior boundary
      // can be omitted without collapsing the entire prefix or suffix.
      if (i != 0 && j != kNumBandEnds - 1 && j > i + 2)
        continue;
      const int ss = kBandEnds[i] + 1, se = kBandEnds[j];
      for (int c = 0; c < cinfo->num_components; ++c) {
        for (int b = 0; b <= kMaxDepth; ++b) {
          if (b > 0)
            costs[c].refine_cost[b - 1][i][j] = measure(MakeScan(c, ss, se, b, b - 1));
          const size_t initial = measure(MakeScan(c, ss, se, 0, b));
          costs[c].initial_cost[b][i][j] = initial;
          if (m->scan_token_info[0].num_nonzeros == 0) {
            // Coarser initial scans and their refinements contain only the
            // same end-of-band run. Keep every DP option at its exact cost.
            for (int coarse = b + 1; coarse <= kMaxDepth; ++coarse) {
              costs[c].initial_cost[coarse][i][j] = initial;
              costs[c].refine_cost[coarse - 1][i][j] = initial;
            }
            break;
          }
        }
      }
    }
  }
  cinfo->scan_info = nullptr;
}

// Equal-length Huffman codes are interchangeable. Select the ordering that
// emits fewer stuffed FF bytes, keeping jpegli's lengths and shared tables.
void OptimizeSymbolOrder(j_compress_ptr cinfo, uint8_t **output) {
  jpeg_comp_master *m = cinfo->master;
  const size_t start = cinfo->dest->next_output_byte - *output;
  for (size_t t = 0; t < m->num_huffman_tables; ++t) {
    if (m->slot_id_map[t] < 16)
      continue;
    auto &table = m->huffman_tables[t];
    auto measure = [&]() {
      jpegli::BuildHuffmanCodeTable(table, &m->coding_tables[t]);
      for (int i = 0; i < cinfo->num_scans; ++i) {
        if (cinfo->scan_info[i].Ss > 0 && m->context_map[m->ac_ctx_offset[i]] == t) {
          // Code lengths are fixed. Estimate only the order-dependent stuffing
          // on a prefix, then write the entire scan once with the chosen table.
          auto &count = m->scan_token_info[i].num_tokens;
          const size_t full_count = count;
          count = std::min<size_t>(count, 32768);
          jpegli::WriteScanData(cinfo, i);
          count = full_count;
        }
      }
      return RewindOutput(cinfo, *output, start);
    };
    const JHUFF_TBL original = table;
    JHUFF_TBL best = table;
    size_t smallest = measure();
    auto try_order = [&](auto reorder) {
      table = original;
      uint8_t *symbols = table.huffval;
      for (int d = 1; d <= 16; ++d) {
        auto *end = symbols + table.bits[d];
        if (table.bits[d] > 1)
          reorder(symbols, end);
        symbols = end;
      }
      if (memcmp(table.huffval, original.huffval, symbols - table.huffval) == 0)
        return;
      size_t bytes = measure();
      if (bytes < smallest) {
        smallest = bytes;
        best = table;
      }
    };
    try_order([](auto first, auto last) { std::reverse(first, last); });
    try_order([](auto first, auto last) { std::rotate(first, first + (last - first) / 2, last); });
    // The magnitude or EOB bits immediately following a code also affect stuffing.
    for (bool ascending : {true, false}) {
      try_order([ascending](auto first, auto last) {
        std::stable_sort(first, last, [ascending](uint8_t a, uint8_t b) {
          using jpegli::kNumExtraBits;
          return ascending ? kNumExtraBits[a] < kNumExtraBits[b]
                           : kNumExtraBits[a] > kNumExtraBits[b];
        });
      });
    }
    table = best;
    jpegli::BuildHuffmanCodeTable(table, &m->coding_tables[t]);
  }
}

// Finish a progressive transcode with coefficients already in zigzag order.
void FinishProgressive(j_compress_ptr cinfo, uint8_t **output, bool optimize_order) {
  jpegli::TokenizeJpeg(cinfo);
  jpegli::OptimizeHuffmanCodes(cinfo);
  jpegli::InitEntropyCoder(cinfo);
  if (optimize_order)
    OptimizeSymbolOrder(cinfo, output);
  jpegli::WriteFrameHeader(cinfo);
  for (int i = 0; i < cinfo->num_scans; ++i) {
    jpegli::WriteScanHeader(cinfo, i);
    jpegli::WriteScanData(cinfo, i);
  }
  jpegli::WriteOutput(cinfo, {0xff, 0xd9});
  cinfo->dest->term_destination(cinfo);
  jpegli_abort_compress(cinfo);
}

struct JpegError {
  jpeg_error_mgr pub;
  jmp_buf jump;

  jpeg_error_mgr *Init() {
    jpeg_std_error(&pub);
    pub.error_exit = [](j_common_ptr c) {
      c->err->output_message(c);
      longjmp(reinterpret_cast<JpegError *>(c->err)->jump, 1);
    };
    return &pub;
  }
};

bool HasTag(jpeg_saved_marker_ptr m, int app, const void *tag, size_t size) {
  return m->marker == JPEG_APP0 + app && m->data_length >= size && !memcmp(m->data, tag, size);
}

struct Decoder {
  jpeg_decompress_struct src{};
  JpegError error;
  jvirt_barray_ptr *coeffs = nullptr;
  bool zigzagged = false;
  std::vector<jpeg_saved_marker_ptr> markers;
  jpeg_saved_marker_ptr mpf = nullptr;
  jpeg_saved_marker_ptr xmp = nullptr;
  bool iso_gain_map = false;
  ~Decoder() { jpeg_destroy_decompress(&src); }

  bool Read(const uint8_t *input, size_t size) {
    src.err = error.Init();
    if (setjmp(error.jump))
      return false;
    jpeg_create_decompress(&src);
    jpeg_mem_src(&src, input, size);
    // jpegli normally supplies a synthetic EOI at EOF.
    src.src->fill_input_buffer = [](j_decompress_ptr) -> boolean { return FALSE; };
    for (int i = 0; i < 16; ++i)
      jpeg_save_markers(&src, JPEG_APP0 + i, 65535);
    jpeg_save_markers(&src, JPEG_COM, 65535);
    if (jpeg_read_header(&src, TRUE) != JPEG_HEADER_OK)
      return false;
    if (src.num_components < 1 || src.num_components > MAX_COMPS_IN_SCAN)
      return false;
    coeffs = jpeg_read_coefficients(&src);
    if (!coeffs || src.err->num_warnings != 0)
      return false;
    // This jpegli version prepends saved markers, including multi-part ICC profiles.
    unsigned xmp_count = 0;
    for (jpeg_saved_marker_ptr m = src.marker_list; m; m = m->next) {
      markers.push_back(m);
      if (HasTag(m, 2, "MPF", 4)) {
        if (mpf)
          return false;
        mpf = m;
      }
      if (HasTag(m, 2, "urn:iso:std:iso:ts:21496:-1", 28))
        iso_gain_map = true;
      if (HasTag(m, 1, jpegli::kXMPTag, sizeof(jpegli::kXMPTag)))
        xmp = ++xmp_count == 1 ? m : nullptr;
    }
    std::reverse(markers.begin(), markers.end());
    return true;
  }
};

void CopySampleRow(Decoder &in, int c, unsigned y, unsigned rows, JBLOCKROW row) {
  const size_t samples = rows * kSampleWidth / kSampleRun;
  size_t width = in.src.comp_info[c].width_in_blocks;
  size_t total = width * in.src.comp_info[c].height_in_blocks;
  auto src = reinterpret_cast<j_common_ptr>(&in.src);
  // Sample short runs throughout the image to retain local end-of-band runs.
  for (unsigned x = 0; x < kSampleWidth; x += kSampleRun) {
    size_t i = (y * kSampleWidth + x) / kSampleRun;
    // Jitter each stratum to avoid aliasing with the block-row width.
    uint32_t jitter = (uint32_t(i) * 2654435761u) >> 16;
    size_t pos = ((uint64_t(i) * 65536 + jitter) * total) / (samples * 65536);
    for (unsigned k = 0; k < kSampleRun; ++k) {
      size_t j = std::min(pos + k, total - 1);
      JBLOCKROW from = *in.src.mem->access_virt_barray(src, in.coeffs[c], j / width, 1, FALSE);
      memcpy(row[x + k], from[j % width], sizeof(JBLOCK));
    }
  }
}

struct Encoder {
  jpeg_compress_struct dst{};
  JpegError error;
  uint8_t *data = nullptr;
  unsigned long size = 0; // Required by jpeg_mem_dest, even where size_t is wider.

  ~Encoder() {
    jpeg_destroy_compress(&dst);
    free(data);
  }

  void Init(Decoder &in) {
    jpeg_create_compress(&dst);
    jpeg_mem_dest(&dst, &data, &size);
    jpeg_copy_critical_parameters(&in.src, &dst);
    dst.optimize_coding = TRUE;
    dst.write_JFIF_header = dst.write_Adobe_marker = FALSE;
  }

  void StartTranscode(Decoder &in, bool strip) {
    jpeg_write_coefficients(&dst, in.coeffs);
    for (jpeg_saved_marker_ptr m : in.markers) {
      if (!strip || HasTag(m, 0, "JFIF", 5) || HasTag(m, 14, "Adobe", 5) ||
          HasTag(m, 2, "ICC_PROFILE", 12)) {
        jpeg_write_marker(&dst, m->marker, m->data, m->data_length);
      }
    }
  }

  bool EncodeSequential(Decoder &in, bool strip) {
    JXL_DASSERT(!in.zigzagged);
    dst.err = error.Init();
    if (setjmp(error.jump))
      return false;
    Init(in);
    jpegli_set_progressive_level(&dst, 0);
    StartTranscode(in, strip);
    jpeg_finish_compress(&dst); // jpegli shuffles the shared coefficients in place.
    in.zigzagged = true;
    return dst.err->num_warnings == 0;
  }

  bool EncodeProgressive(Decoder &in, const Scans &scans, bool strip) {
    dst.err = error.Init();
    if (setjmp(error.jump))
      return false;
    Init(in);
    if (scans.empty()) {
      jpeg_simple_progression(&dst);
    } else {
      dst.scan_info = scans.data();
      dst.num_scans = static_cast<int>(scans.size());
    }
    StartTranscode(in, strip);
    if (!in.zigzagged) {
      jpegli::ZigZagShuffleBlocks(&dst);
      in.zigzagged = true;
    }
    FinishProgressive(&dst, &data, /*optimize_order=*/!scans.empty());
    return dst.err->num_warnings == 0;
  }

  bool Probe(Decoder &in, ScanCosts *costs) {
    JXL_DASSERT(!in.zigzagged);
    dst.err = error.Init();
    if (setjmp(error.jump))
      return false;
    Init(in);
    jpeg_simple_progression(&dst);
    // Probe about one in sixteen 8x8 blocks, capped for large images.
    const size_t pixels = size_t(dst.image_width) * dst.image_height;
    const unsigned rows = std::clamp<size_t>(pixels / (DCTSIZE2 * kSampleWidth * 16), 4, 48);
    dst.image_width = kSampleWidth * DCTSIZE;
    dst.image_height = rows * DCTSIZE;

    j_common_ptr common = reinterpret_cast<j_common_ptr>(&dst);
    jvirt_barray_ptr sample[MAX_COMPS_IN_SCAN];
    size_t blocks[MAX_COMPS_IN_SCAN];
    for (int c = 0; c < dst.num_components; ++c) {
      dst.comp_info[c].h_samp_factor = dst.comp_info[c].v_samp_factor = 1;
      sample[c] = dst.mem->request_virt_barray(common, JPOOL_IMAGE, FALSE, kSampleWidth, rows, 1);
      const jpeg_component_info &comp = in.src.comp_info[c];
      blocks[c] = size_t(comp.width_in_blocks) * comp.height_in_blocks;
    }
    dst.mem->realize_virt_arrays(common);
    jpeg_write_coefficients(&dst, sample);
    for (int c = 0; c < dst.num_components; ++c) {
      for (JDIMENSION y = 0; y < rows; ++y)
        CopySampleRow(in, c, y, rows, *jpegli::GetBlockRow(&dst, c, y));
    }
    EstimateScanCosts(&dst, blocks, costs);
    return dst.err->num_warnings == 0;
  }
};

int BlocksInMCU(const jpeg_decompress_struct &src, int from) {
  int blocks = 0;
  for (int c = from; c < src.num_components; ++c)
    blocks += src.comp_info[c].h_samp_factor * src.comp_info[c].v_samp_factor;
  return blocks;
}

bool MakeOptimizedScans(Decoder &in, Scans *scans) {
  const int nc = in.src.num_components;
  std::vector<ScanCosts> costs(nc);
  if (!Encoder{}.Probe(in, costs.data()))
    return false;

  int group_from = BlocksInMCU(in.src, 0) == nc ? 0 : 1;
  if (BlocksInMCU(in.src, group_from) > C_MAX_BLOCKS_IN_MCU)
    group_from = nc;
  for (int c = 0; c < nc; ++c) {
    if (c <= group_from) {
      scans->push_back(MakeScan(c, 0, 0, 0, 0));
    } else {
      jpeg_scan_info &dc = scans->back();
      dc.component_index[dc.comps_in_scan++] = c;
    }
  }
  size_t num_dc_scans = scans->size();
  for (int c = 0; c < nc; ++c)
    costs[c].Choose(c, scans);
  // Send all first scans before refining, in descending bit-plane order.
  std::stable_sort(scans->begin() + num_dc_scans, scans->end(), [](const auto &a, const auto &b) {
    if (a.Ah == 0 || b.Ah == 0)
      return a.Ah < b.Ah;
    return a.Ah > b.Ah;
  });
  return true;
}

int UpdateGainMapLength(jpeg_saved_marker_ptr xmp, size_t old_size, size_t new_size) {
  if (new_size >= old_size)
    exit(1);
  std::string_view sv(reinterpret_cast<const char *>(xmp->data), xmp->data_length);
  std::string_view gain_mark = ":Semantic=\"GainMap\"";
  size_t gain = sv.find(gain_mark);
  if (gain == sv.npos || sv.find(gain_mark, gain + 1) != sv.npos)
    return 0x100;
  size_t tag_begin = sv.rfind('<', gain);
  size_t tag_end = sv.find('>', gain);
  if (tag_begin == sv.npos || tag_end == sv.npos)
    return 0x200;
  std::string_view tag = sv.substr(tag_begin, tag_end - tag_begin + 1);
  std::string_view len_mark = ":Length=\"";
  size_t n_begin = tag.find(len_mark);
  if (n_begin == tag.npos)
    return 0x300;
  n_begin += len_mark.size();
  size_t n_end = tag.find("\"", n_begin);
  if (n_end == tag.npos || n_end == n_begin)
    return 0x400;
  char *n_begin_p = reinterpret_cast<char *>(xmp->data + tag_begin + n_begin);
  size_t n_got = (size_t)std::strtol(n_begin_p, nullptr, 10);
  if (n_got != old_size)
    return 0x500;
  std::memset(n_begin_p, ' ', n_end - n_begin + 1); // overwrite the end quote
  int n_w = std::snprintf(n_begin_p, n_end - n_begin + 1, "%zu", new_size);
  if (n_w <= 0)
    return 0x600;
  n_begin_p[n_w] = '"';
  // printf(">>> [%.*s]\n", int(n_end - n_begin + 8), n_begin_p - 4);
  return 0;
}

// Locate the TIFF header in the actual JPEG stream. A saved APP2 marker
// contains its payload, but not the file position used by MPEntry offsets.
struct HdrOffsets {
  size_t mpf = 0;      // TIFF header
  size_t vivid = 0;    // APP8 marker start
  size_t app_size = 2; // SOI plus APP segments
};

HdrOffsets FindHdrOffsets(const uint8_t *buf, size_t size) {
  HdrOffsets offsets;
  size_t pos = 2; // SOI
  while (pos < size && buf[pos] == 0xff) {
    while (pos < size && buf[pos] == 0xff)
      ++pos;
    if (size - pos < 3)
      break;
    const int marker = buf[pos++];
    if (marker == 0xda || marker == 0xd9)
      break;
    const size_t len = LoadBE16(buf + pos);
    if (len < 2 || len > size - pos)
      break;
    if (marker == JPEG_APP0 + 2 && len >= 6 && !memcmp(buf + pos + 2, "MPF", 4))
      offsets.mpf = pos + 6;
    if (marker >= JPEG_APP0 && marker <= JPEG_APP0 + 15)
      offsets.app_size += len + 2;
    if (marker == JPEG_APP0 + 8 && len >= 26 && !memcmp(buf + pos + 2, "ITUT35", 6) &&
        buf[pos + 2 + 11] == 2 && buf[pos + 2 + 12] == 1)
      offsets.vivid = pos - 2;
    pos += len;
  }
  return offsets;
}

int EncodeImage(Decoder &dec, bool strip, uint8_t **out_buf, size_t *out_size) {
  // we cannot preserve non-1x1 sampling factors for a single component
  // because jpegli forces them to 1x1 when writing coefficients
  if (dec.src.num_components == 1)
    if (dec.src.comp_info[0].h_samp_factor != 1 || dec.src.comp_info[0].v_samp_factor != 1)
      return 0x10;
  // a DQT marker can redefine a slot after a component has latched its table
  // jpeg_copy_critical_parameters() copies the final slot values
  // so each component's saved table must still match its slot.
  for (int c = 0; c < dec.src.num_components; c++) {
    jpeg_component_info &comp = dec.src.comp_info[c];
    JQUANT_TBL *slot = dec.src.quant_tbl_ptrs[comp.quant_tbl_no];
    if (!comp.quant_table || !slot)
      return 0x10;
    if (memcmp(comp.quant_table->quantval, slot->quantval, sizeof(slot->quantval)))
      return 0x10;
  }

  Scans scans;

  Encoder sequential;
  if (dec.src.image_width * dec.src.image_height < 65536) {
    bool can_interleave = BlocksInMCU(dec.src, 0) <= C_MAX_BLOCKS_IN_MCU;
    if (dec.src.num_components == 1 || can_interleave)
      if (!sequential.EncodeSequential(dec, strip))
        return 0x20;
  } else {
    if (!MakeOptimizedScans(dec, &scans))
      return 0x20;
  }

  Encoder progressive;
  if (!progressive.EncodeProgressive(dec, scans, strip))
    return 0x30;

  Encoder &best = sequential.data && sequential.size <= progressive.size ? sequential : progressive;
  *out_buf = best.data;
  *out_size = best.size;
  best.data = nullptr;
  return 0;
}

} // namespace

int ect_jpeg(const uint8_t *in_buf, size_t in_size, uint8_t **out_buf, size_t *out_size,
             unsigned _mode, bool strip) {
  *out_buf = nullptr;
  *out_size = 0;
  if (!in_buf || in_size == 0 || in_size > ULONG_MAX)
    return 0x1;
  int ret = 0;
  Decoder dec;
  if (!dec.Read(in_buf, in_size))
    return 0x2;
  const size_t tail = dec.src.src->bytes_in_buffer;

  // normal jpeg
  if (!dec.mpf) {
    if (tail != 0)
      return 0x3;
    return EncodeImage(dec, strip, out_buf, out_size);
  }

  // below to process extended jpeg, like hdr
  // https://developer.android.com/media/platform/hdr-image-format
  // 1. Google Ultra HDR (JPEG/R), was introduced in 2023
  // 2. ISO 21496-1, was introduced in 2025
  // since android 15, will encode 1 + 2
  if (strip || tail == 0)
    return 0x3;
  size_t base_size = in_size - tail;

  // below are ugly checks

  // the MPF stores TIFF offsets relative to the APP2 TIFF header
  // each MPEntry contains the image size at +4 and its offset at +8
  const std::vector<uint8_t> tiff(dec.mpf->data + 4, dec.mpf->data + dec.mpf->data_length);
  const size_t count = jxl::FindExifTagPosition(tiff, 0xb001); // NumberOfImages
  const size_t table = jxl::FindExifTagPosition(tiff, 0xb002); // MPEntry
  if (!count || !table)
    return 0x4;
  bool little = tiff[0] == 'I';
  auto get16 = little ? LoadLE16 : LoadBE16;
  auto get32 = little ? LoadLE32 : LoadBE32;
  // NumberOfImages is one LONG; MPEntry is two 16-byte records of TIFF type UNDEFINED
  if (get16(&tiff[count]) != 4 || get32(&tiff[count + 2]) != 1 || get32(&tiff[count + 6]) != 2)
    return 0x4;
  if (get16(&tiff[table]) != 7 || get32(&tiff[table + 2]) != 32)
    return 0x4;
  const size_t entries = get32(&tiff[table + 6]);
  const size_t ifd = get32(tiff.data() + 4);
  const size_t ifd_end = ifd + 2 + 12 * get16(&tiff[ifd]) + 4;
  if (entries < ifd_end || entries > tiff.size() || tiff.size() - entries < 32)
    return 0x5;
  const HdrOffsets offsets = FindHdrOffsets(in_buf, base_size);
  const uint8_t *first = &tiff[entries];
  const uint8_t *second = first + 16;
  // pixel files can have a stale primary size, use the decoded EOI and the secondary entry
  if (!offsets.mpf || get32(first + 8) != 0)
    return 0x5;
  size_t gain_size = get32(second + 4);
  if (!gain_size || gain_size > tail || get32(second + 8) != base_size - offsets.mpf)
    return 0x5;

  const uint8_t *trailer = in_buf + base_size + gain_size;
  const size_t trailer_size = tail - gain_size;
  // HDR Vivid stores two distances to the gain map, in big endian.
  if (offsets.vivid && (LoadBE32(in_buf + offsets.vivid + 20) != base_size - offsets.vivid ||
                        LoadBE32(in_buf + offsets.vivid + 24) != base_size - offsets.app_size))
    return 0x5;

  // optimize gain map image
  const uint8_t *gain_buf = in_buf + base_size;
  Decoder dec_gain;
  if (!dec_gain.Read(gain_buf, gain_size))
    return 0x6;
  if (dec_gain.src.src->bytes_in_buffer != 0)
    return 0x6;
  if (!dec.xmp && !dec_gain.iso_gain_map)
    return 0x6; // at least one
  uint8_t *gain_out_buf = nullptr;
  size_t gain_out_size = 0;
  ret = EncodeImage(dec_gain, false, &gain_out_buf, &gain_out_size);
  if (ret != 0)
    return ret;
  std::unique_ptr<uint8_t, decltype(&free)> gain_out_buf_(gain_out_buf, free);
  if (gain_out_size < gain_size) {
    if (dec.xmp) {
      ret = UpdateGainMapLength(dec.xmp, gain_size, gain_out_size);
      if (ret != 0)
        return ret;
    }
    gain_buf = gain_out_buf;
    gain_size = gain_out_size;
  }

  ret = EncodeImage(dec, false, out_buf, out_size);
  if (ret != 0)
    return ret;
  if (*out_size > UINT32_MAX || gain_size + trailer_size > ULONG_MAX - *out_size)
    return 0x7;

  const HdrOffsets out = FindHdrOffsets(*out_buf, *out_size);
  if (!out.mpf || (offsets.vivid && !out.vivid))
    return 0x8;
  if (out.vivid) {
    StoreBE32(*out_size - out.vivid, *out_buf + out.vivid + 20);
    StoreBE32(*out_size - out.app_size, *out_buf + out.vivid + 24);
  }
  uint8_t *entry = *out_buf + out.mpf + entries;
  auto put32 = little ? StoreLE32 : StoreBE32;
  put32(*out_size, entry + 4);
  put32(gain_size, entry + 16 + 4);
  put32(*out_size - out.mpf, entry + 16 + 8);
  *out_buf = static_cast<uint8_t *>(realloc(*out_buf, *out_size + gain_size + trailer_size));
  memcpy(*out_buf + *out_size, gain_buf, gain_size);
  memcpy(*out_buf + *out_size + gain_size, trailer, trailer_size);
  *out_size += gain_size + trailer_size;
  return 0;
}
