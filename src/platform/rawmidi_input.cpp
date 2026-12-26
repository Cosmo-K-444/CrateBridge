#include "platform/rawmidi_input.hpp"

#include <algorithm>
#include <sstream>

#include "core/logger.hpp"

#if CRATEBRIDGE_HAVE_ALSA
#include <alsa/asoundlib.h>
#endif

namespace cratebridge {

RawMidiInput::~RawMidiInput() { close(); }

std::vector<RawMidiPortInfo> RawMidiInput::enumerate_input_ports() {
  std::vector<RawMidiPortInfo> out;
#if CRATEBRIDGE_HAVE_ALSA
  int card = -1;
  while (snd_card_next(&card) >= 0 && card >= 0) {
    std::string ctl_name = "hw:" + std::to_string(card);
    snd_ctl_t* ctl = nullptr;
    if (snd_ctl_open(&ctl, ctl_name.c_str(), 0) < 0) continue;

    int dev = -1;
    while (snd_ctl_rawmidi_next_device(ctl, &dev) >= 0 && dev >= 0) {
      snd_rawmidi_info_t* info = nullptr;
      snd_rawmidi_info_alloca(&info);
      snd_rawmidi_info_set_device(info, static_cast<unsigned int>(dev));
      snd_rawmidi_info_set_stream(info, SND_RAWMIDI_STREAM_INPUT);
      if (snd_ctl_rawmidi_info(ctl, info) < 0) continue;

      unsigned int subs = snd_rawmidi_info_get_subdevices_count(info);
      for (unsigned int sub = 0; sub < subs; ++sub) {
        snd_rawmidi_info_set_subdevice(info, sub);
        if (snd_ctl_rawmidi_info(ctl, info) < 0) continue;
        std::string pname = snd_rawmidi_info_get_subdevice_name(info);
        if (pname.empty()) pname = snd_rawmidi_info_get_name(info);
        RawMidiPortInfo pi;
        pi.device_id = "hw:" + std::to_string(card) + "," +
                       std::to_string(dev) + "," + std::to_string(sub);
        pi.name = pname;
        pi.preferred_mpc_private =
            (pname.find("Private") != std::string::npos) ||
            (pname.find("Virtual RawMIDI") != std::string::npos);
        out.push_back(std::move(pi));
      }
    }
    snd_ctl_close(ctl);
  }
#endif
  return out;
}

Error RawMidiInput::open_preferred() {
  close();
#if CRATEBRIDGE_HAVE_ALSA
  auto ports = enumerate_input_ports();
  if (ports.empty()) {
    Logger::instance().log(LogLevel::Warn, "rawmidi", "no ALSA RawMIDI input ports found");
    return Error::make(ErrorCode::NotFound, "No ALSA RawMIDI input ports found");
  }

  for (const auto& p : ports) {
    Logger::instance().log(LogLevel::Info, "rawmidi",
                           "found port " + p.device_id + " name=\"" + p.name + "\"" +
                               (p.preferred_mpc_private ? " [preferred]" : ""));
  }

  auto it = std::find_if(ports.begin(), ports.end(),
                         [](const RawMidiPortInfo& p) { return p.preferred_mpc_private; });
  if (it == ports.end()) {
    Logger::instance().log(LogLevel::Warn, "rawmidi",
                           "no Virtual RawMIDI / Private port matched; leaving RawMIDI closed");
    return Error::make(ErrorCode::NotFound,
                       "No Virtual RawMIDI / Private input port found");
  }

  snd_rawmidi_t* in = nullptr;
  int rc = snd_rawmidi_open(&in, nullptr, it->device_id.c_str(), SND_RAWMIDI_NONBLOCK);
  if (rc < 0) {
    std::string msg = "snd_rawmidi_open(" + it->device_id + ") failed: " + snd_strerror(rc);
    Logger::instance().log(LogLevel::Warn, "rawmidi", msg);
    return Error::make(ErrorCode::IoError, msg);
  }
  handle_ = in;
  active_name_ = it->device_id + " (" + it->name + ")";
  Logger::instance().log(LogLevel::Info, "rawmidi", "opened " + active_name_);
  return Error::success();
#else
  return Error::make(ErrorCode::Unsupported, "ALSA RawMIDI unavailable on this host");
#endif
}

void RawMidiInput::close() {
#if CRATEBRIDGE_HAVE_ALSA
  if (handle_) {
    snd_rawmidi_close(static_cast<snd_rawmidi_t*>(handle_));
    handle_ = nullptr;
  }
#else
  handle_ = nullptr;
#endif
  active_name_.clear();
}

std::vector<MappedEvent> RawMidiInput::feed_bytes(const std::uint8_t* data,
                                                  std::size_t len) {
  std::vector<MappedEvent> events;
  for (std::size_t i = 0; i < len; ++i) {
    std::uint8_t b = data[i];
    if (b >= 0xF8u) continue;  // Realtime clock/active sensing
    if (b & 0x80u) {
      running_status_ = b;
      data_pos_ = 0;
      continue;
    }
    if (running_status_ == 0) continue;
    std::uint8_t msg_type = running_status_ & 0xF0u;
    std::size_t needed = (msg_type == 0xC0u || msg_type == 0xD0u) ? 1u : 2u;
    data_[data_pos_++] = b;
    if (data_pos_ < needed) continue;
    data_pos_ = 0;

    std::uint8_t d1 = data_[0];
    std::uint8_t d2 = (needed == 2u) ? data_[1] : 0u;

    // Conservative baseline routing for standard pad notes (36..51) & Q-Link CCs (16..19).
    // All other hardware-specific MPC buttons/encoders are logged explicitly at Debug level
    // without guessing unverified IDs.
    if (msg_type == 0x90u && d2 > 0u && d1 >= 36u && d1 <= 51u) {
      events.push_back(ControlMap::map(HardwareControlId::Pad,
                                       static_cast<int>(d1 - 36u), shift_held_));
    } else if (msg_type == 0xB0u && d1 >= 16u && d1 <= 19u) {
      int delta = (d2 >= 64u) ? (static_cast<int>(d2) - 128) : static_cast<int>(d2);
      HardwareControlId cid = static_cast<HardwareControlId>(
          static_cast<int>(HardwareControlId::QLink1) + static_cast<int>(d1 - 16u));
      events.push_back(ControlMap::map(cid, delta, shift_held_));
    } else if (msg_type == 0xB0u || msg_type == 0x90u || msg_type == 0x80u) {
      std::ostringstream ss;
      ss << "status=0x" << std::hex << static_cast<int>(running_status_)
         << " d1=" << std::dec << static_cast<int>(d1)
         << " d2=" << static_cast<int>(d2);
      std::string entry = ss.str();
      {
        std::lock_guard<std::mutex> lock(unmapped_mutex_);
        unmapped_ring_.push_back(entry);
        if (unmapped_ring_.size() > 64) {
          unmapped_ring_.erase(unmapped_ring_.begin());
        }
      }
      Logger::instance().log(LogLevel::Debug, "rawmidi", "unmapped MIDI " + entry);
    }
  }
  return events;
}

std::vector<std::string> RawMidiInput::recent_unmapped(std::size_t max_count) const {
  std::lock_guard<std::mutex> lock(unmapped_mutex_);
  if (unmapped_ring_.size() <= max_count) return unmapped_ring_;
  return std::vector<std::string>(
      unmapped_ring_.end() - static_cast<std::ptrdiff_t>(max_count),
      unmapped_ring_.end());
}

std::vector<MappedEvent> RawMidiInput::poll_events() {
#if CRATEBRIDGE_HAVE_ALSA
  if (!handle_) return {};
  std::uint8_t buf[256];
  std::vector<MappedEvent> out;
  for (;;) {
    ssize_t n = snd_rawmidi_read(static_cast<snd_rawmidi_t*>(handle_), buf, sizeof(buf));
    if (n <= 0) break;
    auto evs = feed_bytes(buf, static_cast<std::size_t>(n));
    out.insert(out.end(), evs.begin(), evs.end());
  }
  return out;
#else
  return {};
#endif
}

}  // namespace cratebridge
