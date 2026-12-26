#include "kit-builder/kit_builder.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/path_safety.hpp"
#include "preview/audio_decoder.hpp"

namespace cratebridge {

namespace fs = std::filesystem;

namespace {
std::string xml_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out += c; break;
    }
  }
  return out;
}
}  // namespace

KitBuilder::KitBuilder(std::string kit_name) : kit_name_(std::move(kit_name)) {}

void KitBuilder::set_kit_name(const std::string& name) {
  if (!name.empty()) kit_name_ = name;
}

Error KitBuilder::assign_pad(int pad_index, const Node& sample_node, int mute_group) {
  if (pad_index < 0 || pad_index >= 16) {
    return Error::make(ErrorCode::InvalidPath, "Pad index must be 0..15");
  }
  if (sample_node.name.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Sample node name is empty");
  }
  clear_pad(pad_index);
  PadAssignment p;
  p.pad_index = pad_index;
  p.sample_node = sample_node;
  p.sample_name = sample_node.name;
  p.mute_group = std::clamp(mute_group, 0, 32);
  pads_.push_back(std::move(p));
  std::sort(pads_.begin(), pads_.end(),
            [](const PadAssignment& a, const PadAssignment& b) {
              return a.pad_index < b.pad_index;
            });
  return Error::success();
}

Error KitBuilder::set_mute_group(int pad_index, int mute_group) {
  for (auto& p : pads_) {
    if (p.pad_index == pad_index) {
      p.mute_group = std::clamp(mute_group, 0, 32);
      return Error::success();
    }
  }
  return Error::make(ErrorCode::NotFound, "Pad is not assigned");
}

void KitBuilder::clear_pad(int pad_index) {
  pads_.erase(std::remove_if(pads_.begin(), pads_.end(),
                             [pad_index](const PadAssignment& p) {
                               return p.pad_index == pad_index;
                             }),
              pads_.end());
}

std::string KitBuilder::render_xpm_xml(const std::string& program_data_subdir) const {
  std::ostringstream os;
  os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
  os << "<MPCVObject>\n";
  os << "  <Version><File_Version>2.1</File_Version></Version>\n";
  os << "  <Program type=\"Drum\">\n";
  os << "    <ProgramName>" << xml_escape(kit_name_) << "</ProgramName>\n";
  os << "    <Instruments>\n";
  for (const auto& p : pads_) {
    std::string rel = program_data_subdir + "/" + p.sample_name;
    os << "      <Instrument number=\"" << (p.pad_index + 1) << "\">\n";
    os << "        <MuteGroup>" << p.mute_group << "</MuteGroup>\n";
    os << "        <Layers>\n";
    os << "          <Layer number=\"1\">\n";
    os << "            <SampleName>" << xml_escape(p.sample_name) << "</SampleName>\n";
    os << "            <SampleFile>" << xml_escape(rel) << "</SampleFile>\n";
    os << "          </Layer>\n";
    os << "        </Layers>\n";
    os << "      </Instrument>\n";
  }
  os << "    </Instruments>\n";
  os << "  </Program>\n";
  os << "</MPCVObject>\n";
  return os.str();
}

Error KitBuilder::export_standalone_kit(RemoteSource& source,
                                        const std::string& local_dest_dir) const {
  auto valid = validate_single_filename(kit_name_);
  if (!valid.ok()) return valid.error;

  std::string data_subdir = kit_name_ + "_[ProgramData]";
  fs::path dest_root(local_dest_dir);
  fs::path data_dir = dest_root / data_subdir;
  std::error_code ec;
  fs::create_directories(data_dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot create kit output directory");
  }

  // Copy each assigned sample into _[ProgramData] via RemoteSource.
  for (const auto& p : pads_) {
    fs::path sample_dest = data_dir / p.sample_name;
    Error dl = source.download(p.sample_node, sample_dest.string(), nullptr);
    if (!dl.ok()) {
      return Error::make(dl.code, "Failed copying kit sample '" + p.sample_name + "': " + dl.message);
    }
  }

  fs::path xpm_path = dest_root / (kit_name_ + ".xpm");
  std::ofstream ofs(xpm_path, std::ios::binary | std::ios::trunc);
  if (!ofs) {
    return Error::make(ErrorCode::IoError, "Cannot write .xpm file");
  }
  std::string xml = render_xpm_xml(data_subdir);
  ofs.write(xml.data(), static_cast<std::streamsize>(xml.size()));
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Failed finalizing .xpm file");
}

Error KitBuilder::audition_pad(int pad_index, RemoteSource& source,
                               AudioOutput& output) const {
  auto it = std::find_if(pads_.begin(), pads_.end(),
                         [pad_index](const PadAssignment& p) {
                           return p.pad_index == pad_index;
                         });
  if (it == pads_.end()) {
    return Error::make(ErrorCode::NotFound, "Pad has no assigned sample");
  }
  std::size_t len = static_cast<std::size_t>(
      it->sample_node.size > 0 ? std::min<std::uint64_t>(it->sample_node.size, 8ull * 1024ull * 1024ull)
                               : (8ull * 1024ull * 1024ull));
  auto raw = source.read_range(it->sample_node, 0, len);
  if (!raw.ok()) return raw.error;
  auto decoded = AudioDecoder::decode(raw.value);
  if (!decoded.ok()) return decoded.error;
  if (!output.is_open()) {
    Error oe = output.open_preferred();
    if (!oe.ok()) return oe;
  }
  return output.write_stereo_float(decoded.value, perceptual_gain(0.28f));
}

}  // namespace cratebridge
