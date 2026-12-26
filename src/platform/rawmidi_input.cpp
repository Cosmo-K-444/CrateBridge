#include "platform/rawmidi_input.hpp"

#include <algorithm>
#include <cerrno>
#include <iomanip>
#include <sstream>

#include "core/logger.hpp"

#if CRATEBRIDGE_HAVE_ALSA
#include <alsa/asoundlib.h>
#endif

namespace cratebridge {

namespace {

std::string hex_byte(std::uint8_t b) {
  std::ostringstream ss;
  ss << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
     << static_cast<int>(b);
  return ss.str();
}

}  // namespace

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
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    discovered_ports_ = ports;
    last_read_error_.clear();
  }
  if (ports.empty()) {
    Logger::instance().log(LogLevel::Warn, "rawmidi", "no ALSA RawMIDI input ports found");
    return Error::make(ErrorCode::NotFound, "No ALSA RawMIDI input ports found");
  }

  for (const auto& p : ports) {
    Logger::instance().log(LogLevel::Info, "rawmidi",
                           "found port " + p.device_id + " name=\"" + p.name + "\"" +
                               (p.preferred_mpc_private ? " [preferred]" : ""));
  }

  // Open every matching Virtual RawMIDI / Private subdevice so Diagnostics
  // can report whichever port emits dial/button bytes on hardware.
  std::string last_err;
  for (const auto& p : ports) {
    if (!p.preferred_mpc_private) continue;
    snd_rawmidi_t* in = nullptr;
    int rc = snd_rawmidi_open(&in, nullptr, p.device_id.c_str(), SND_RAWMIDI_NONBLOCK);
    if (rc < 0) {
      last_err = "snd_rawmidi_open(" + p.device_id + ") failed: " + snd_strerror(rc);
      Logger::instance().log(LogLevel::Warn, "rawmidi", last_err);
      continue;
    }
    PortState ps;
    ps.handle = in;
    ps.device_id = p.device_id;
    ps.name = p.name;
    open_ports_.push_back(std::move(ps));
    Logger::instance().log(LogLevel::Info, "rawmidi",
                           "opened " + p.device_id + " (" + p.name + ")");
  }

  if (open_ports_.empty()) {
    return Error::make(ErrorCode::NotFound,
                       last_err.empty() ? "No Virtual RawMIDI / Private input port found"
                                        : last_err);
  }
  return Error::success();
#else
  return Error::make(ErrorCode::Unsupported, "ALSA RawMIDI unavailable on this host");
#endif
}

void RawMidiInput::close() {
#if CRATEBRIDGE_HAVE_ALSA
  for (auto& ps : open_ports_) {
    if (ps.handle) {
      snd_rawmidi_close(static_cast<snd_rawmidi_t*>(ps.handle));
      ps.handle = nullptr;
    }
  }
#endif
  open_ports_.clear();
}

bool RawMidiInput::is_open() const {
  return !open_ports_.empty();
}

std::string RawMidiInput::active_port_name() const {
  if (open_ports_.empty()) return {};
  std::ostringstream ss;
  for (std::size_t i = 0; i < open_ports_.size(); ++i) {
    if (i > 0) ss << ", ";
    ss << open_ports_[i].device_id << " (" << open_ports_[i].name << ")";
  }
  return ss.str();
}

std::vector<std::string> RawMidiInput::open_port_names() const {
  std::vector<std::string> out;
  for (const auto& ps : open_ports_) {
    out.push_back(ps.device_id + " (" + ps.name + ")");
  }
  return out;
}

std::vector<RawMidiPortInfo> RawMidiInput::discovered_ports() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return discovered_ports_;
}

std::string RawMidiInput::last_read_error() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return last_read_error_;
}

void RawMidiInput::push_unmapped(const std::string& entry) {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    unmapped_ring_.push_back(entry);
    if (unmapped_ring_.size() > 64) {
      unmapped_ring_.erase(unmapped_ring_.begin());
    }
  }
  Logger::instance().log(LogLevel::Debug, "rawmidi", "unmapped MIDI " + entry);
}

std::vector<MappedEvent> RawMidiInput::parse_port_bytes(PortState& ps,
                                                        const std::uint8_t* data,
                                                        std::size_t len) {
  std::vector<MappedEvent> events;
  bytes_rx_.fetch_add(len);

  for (std::size_t i = 0; i < len; ++i) {
    std::uint8_t b = data[i];
    if (b >= 0xF8u) continue;  // Realtime clock/active sensing

    // SysEx handling without clobbering running_status_.
    if (b == 0xF0u) {
      ps.in_sysex = true;
      ps.sysex_buf.clear();
      ps.sysex_buf.push_back(b);
      continue;
    }
    if (ps.in_sysex) {
      if (ps.sysex_buf.size() < 24u) {
        ps.sysex_buf.push_back(b);
      }
      if (b == 0xF7u) {
        ps.in_sysex = false;
        msgs_rx_.fetch_add(1);
        std::ostringstream ss;
        ss << "[" << ps.device_id << "] sysex=";
        for (std::size_t k = 0; k < ps.sysex_buf.size(); ++k) {
          if (k > 0) ss << ' ';
          ss << hex_byte(ps.sysex_buf[k]);
        }
        push_unmapped(ss.str());
        ps.sysex_buf.clear();
      } else if (b & 0x80u) {
        // Unexpected non-SysEx status cancels incomplete SysEx.
        ps.in_sysex = false;
        ps.sysex_buf.clear();
        if (b < 0xF0u) {
          ps.running_status = b;
          ps.data_pos = 0;
        }
      }
      continue;
    }

    if (b & 0x80u) {
      if (b < 0xF0u) {
        ps.running_status = b;
        ps.data_pos = 0;
      } else {
        ps.running_status = 0;
        ps.data_pos = 0;
        msgs_rx_.fetch_add(1);
        push_unmapped("[" + ps.device_id + "] status=0x" + hex_byte(b));
      }
      continue;
    }

    if (ps.running_status == 0) continue;
    std::uint8_t msg_type = ps.running_status & 0xF0u;
    std::size_t needed = (msg_type == 0xC0u || msg_type == 0xD0u) ? 1u : 2u;
    ps.data[ps.data_pos++] = b;
    if (ps.data_pos < needed) continue;
    ps.data_pos = 0;

    std::uint8_t d1 = ps.data[0];
    std::uint8_t d2 = (needed == 2u) ? ps.data[1] : 0u;
    msgs_rx_.fetch_add(1);

    // Conservative baseline routing for standard pad notes (36..51) & Q-Link CCs (16..19).
    // All other hardware-specific MPC buttons/encoders/dials are captured honestly
    // without guessing unverified IDs.
    if (msg_type == 0x90u && d2 > 0u && d1 >= 36u && d1 <= 51u) {
      events.push_back(ControlMap::map(HardwareControlId::Pad,
                                       static_cast<int>(d1 - 36u), shift_held_));
    } else if (msg_type == 0xB0u && d1 >= 16u && d1 <= 19u) {
      int delta = (d2 >= 64u) ? (static_cast<int>(d2) - 128) : static_cast<int>(d2);
      HardwareControlId cid = static_cast<HardwareControlId>(
          static_cast<int>(HardwareControlId::QLink1) + static_cast<int>(d1 - 16u));
      events.push_back(ControlMap::map(cid, delta, shift_held_));
    } else {
      std::ostringstream ss;
      ss << "[" << ps.device_id << "] status=0x" << hex_byte(ps.running_status)
         << " d1=" << static_cast<int>(d1);
      if (needed == 2u) ss << " d2=" << static_cast<int>(d2);
      push_unmapped(ss.str());
    }
  }
  return events;
}

std::vector<MappedEvent> RawMidiInput::feed_bytes(const std::uint8_t* data,
                                                  std::size_t len) {
  return parse_port_bytes(test_port_, data, len);
}

std::vector<MappedEvent> RawMidiInput::feed_bytes_from(const std::string& port_id,
                                                       const std::uint8_t* data,
                                                       std::size_t len) {
  test_port_.device_id = port_id;
  return parse_port_bytes(test_port_, data, len);
}

std::vector<std::string> RawMidiInput::recent_unmapped(std::size_t max_count) const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  if (unmapped_ring_.size() <= max_count) return unmapped_ring_;
  return std::vector<std::string>(
      unmapped_ring_.end() - static_cast<std::ptrdiff_t>(max_count),
      unmapped_ring_.end());
}

std::vector<MappedEvent> RawMidiInput::poll_events() {
#if CRATEBRIDGE_HAVE_ALSA
  if (open_ports_.empty()) return {};
  std::uint8_t buf[256];
  std::vector<MappedEvent> out;
  for (auto& ps : open_ports_) {
    if (!ps.handle) continue;
    for (;;) {
      ssize_t n = snd_rawmidi_read(static_cast<snd_rawmidi_t*>(ps.handle), buf, sizeof(buf));
      if (n > 0) {
        auto evs = parse_port_bytes(ps, buf, static_cast<std::size_t>(n));
        out.insert(out.end(), evs.begin(), evs.end());
      } else {
        if (n < 0 && n != -EAGAIN) {
          std::string err = ps.device_id + ": " + snd_strerror(static_cast<int>(n));
          std::lock_guard<std::mutex> lock(state_mutex_);
          last_read_error_ = err;
        }
        break;
      }
    }
  }
  return out;
#else
  return {};
#endif
}

}  // namespace cratebridge
