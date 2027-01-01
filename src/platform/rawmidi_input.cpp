#include "platform/rawmidi_input.hpp"
#include "platform/dispswap_midi.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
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

bool midi_file_log_enabled() {
  static const bool enabled = []() -> bool {
    const char* env = std::getenv("CRATEBRIDGE_MIDI_LOG");
    if (!env) return false;
    return std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0;
  }();
  return enabled;
}

std::int64_t steady_now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool is_qlink_adjust_action(ControlAction a) {
  return a == ControlAction::AdjustSeekOffset ||
         a == ControlAction::AdjustTargetBpm ||
         a == ControlAction::AdjustPitchSemi ||
         a == ControlAction::AdjustPreviewVol;
}

bool is_configured_exit_note(std::uint8_t note) {
  static const CbDsExitNotes kExitNotes = []() {
    CbDsExitNotes cfg{};
    cb_ds_parse_exit_notes(std::getenv("CRATEBRIDGE_EXIT_NOTES"), &cfg);
    return cfg;
  }();
  return cb_ds_is_exit_note(&kExitNotes, note) != 0;
}

bool is_private_port_identity(const std::string& device_id, const std::string& name) {
  return (device_id == "private") ||
         (device_id.find(",0,1") != std::string::npos) ||
         (name.find("Private") != std::string::npos);
}

}  // namespace

int RawMidiInput::decode_relative_cc(std::uint8_t d2) {
  if (d2 >= 1u && d2 <= 63u) return static_cast<int>(d2);
  if (d2 >= 65u && d2 <= 127u) return -static_cast<int>(128u - d2);
  return 0;
}

void RawMidiInput::coalesce_qlink_events(std::vector<MappedEvent>& events) {
  if (events.size() < 2) return;
  std::vector<MappedEvent> out;
  out.reserve(events.size());
  int last_idx[4] = {-1, -1, -1, -1};
  auto slot_for = [](ControlAction a) -> int {
    switch (a) {
      case ControlAction::AdjustSeekOffset: return 0;
      case ControlAction::AdjustTargetBpm: return 1;
      case ControlAction::AdjustPitchSemi: return 2;
      case ControlAction::AdjustPreviewVol: return 3;
      default: return -1;
    }
  };
  for (const auto& ev : events) {
    int s = slot_for(ev.action);
    if (s >= 0 && last_idx[s] >= 0) {
      out[static_cast<std::size_t>(last_idx[s])].value += ev.value;
      continue;
    }
    if (s >= 0) {
      last_idx[s] = static_cast<int>(out.size());
    } else if (ev.action == ControlAction::QLinkTouch) {
      // Preserve ordering relative to touch/release boundaries.
      for (int& idx : last_idx) idx = -1;
    }
    out.push_back(ev);
  }
  out.erase(std::remove_if(out.begin(), out.end(),
                           [](const MappedEvent& ev) {
                             return is_qlink_adjust_action(ev.action) && ev.value == 0;
                           }),
            out.end());
  events.swap(out);
}

RawMidiInput::~RawMidiInput() { close(); }

bool RawMidiInput::is_matching_mpc_port_name(const std::string& pname) {
  return (pname.find("MPC Studio") != std::string::npos) ||
         (pname.find("MPC ") != std::string::npos) ||
         (pname.find("Private") != std::string::npos) ||
         (pname.find("Virtual RawMIDI") != std::string::npos);
}

bool RawMidiInput::is_identity_reply_sysex(const std::vector<std::uint8_t>& buf) {
  // Standard MIDI Universal Non-Realtime Identity Reply: F0 7E <dev> 06 02 ... F7
  return buf.size() >= 5u && buf[0] == 0xF0u && buf[1] == 0x7Eu &&
         buf[3] == 0x06u && buf[4] == 0x02u;
}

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
        pi.preferred_mpc_private = is_matching_mpc_port_name(pname);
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
    std::lock_guard<std::mutex> lock(state_mutex_);
    discovered_ports_.clear();
    last_read_error_.clear();
    Logger::instance().log(LogLevel::Warn, "rawmidi", "no ALSA RawMIDI input ports found");
    return Error::make(ErrorCode::NotFound, "No ALSA RawMIDI input ports found");
  }

  std::string last_err;
  for (auto& p : ports) {
    Logger::instance().log(LogLevel::Info, "rawmidi",
                           "found port " + p.device_id + " name=\"" + p.name + "\"" +
                               (p.preferred_mpc_private ? " [match]" : ""));
    if (!p.preferred_mpc_private) {
      p.status = "skipped";
      continue;
    }
    snd_rawmidi_t* in = nullptr;
    int rc = snd_rawmidi_open(&in, nullptr, p.device_id.c_str(), SND_RAWMIDI_NONBLOCK);
    if (rc < 0) {
      p.status = (rc == -EBUSY) ? "busy" : snd_strerror(rc);
      last_err = "snd_rawmidi_open(" + p.device_id + ") failed: " + snd_strerror(rc);
      Logger::instance().log(LogLevel::Warn, "rawmidi", last_err);
      continue;
    }
    p.status = "open";
    PortState ps;
    ps.handle = in;
    ps.device_id = p.device_id;
    ps.name = p.name;
    open_ports_.push_back(std::move(ps));
    Logger::instance().log(LogLevel::Info, "rawmidi",
                           "opened " + p.device_id + " (" + p.name + ")");
  }

  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    discovered_ports_ = ports;
    last_read_error_.clear();
  }

  if (open_ports_.empty()) {
    return Error::make(ErrorCode::NotFound,
                       last_err.empty() ? "No matching MPC / Virtual RawMIDI input port found"
                                        : last_err);
  }
  return Error::success();
#else
  return Error::make(ErrorCode::Unsupported, "ALSA RawMIDI unavailable on this host");
#endif
}

Error RawMidiInput::send_identity_inquiry() {
#if CRATEBRIDGE_HAVE_ALSA
  // Standard MIDI Universal Non-Realtime Device Inquiry (no proprietary bytes).
  const std::uint8_t kInquiry[] = {0xF0u, 0x7Eu, 0x7Fu, 0x06u, 0x01u, 0xF7u};
  int sent = 0;
  std::string last_err;
  for (const auto& ps : open_ports_) {
    snd_rawmidi_t* out = nullptr;
    int rc = snd_rawmidi_open(nullptr, &out, ps.device_id.c_str(), SND_RAWMIDI_NONBLOCK);
    if (rc < 0 || !out) {
      last_err = ps.device_id + ": " + snd_strerror(rc);
      continue;
    }
    ssize_t w = snd_rawmidi_write(out, kInquiry, sizeof(kInquiry));
    snd_rawmidi_drain(out);
    snd_rawmidi_close(out);
    if (w == static_cast<ssize_t>(sizeof(kInquiry))) {
      ++sent;
      Logger::instance().log(LogLevel::Info, "rawmidi",
                             "sent standard Identity Inquiry on " + ps.device_id);
    } else if (w < 0) {
      last_err = ps.device_id + ": " + snd_strerror(static_cast<int>(w));
    }
  }
  if (sent == 0) {
    return Error::make(ErrorCode::IoError,
                       last_err.empty() ? "No RawMIDI output port accepted inquiry" : last_err);
  }
  return Error::success();
#else
  return Error::make(ErrorCode::Unsupported, "ALSA RawMIDI unavailable on this host");
#endif
}

void RawMidiInput::set_qlink_bank_leds(int bank) {
#if CRATEBRIDGE_HAVE_ALSA
  const int b = (bank >= 1 && bank <= 3) ? bank : 1;
  const std::uint8_t pkt[12] = {
      0xB0u, 90u, static_cast<std::uint8_t>(b == 1 ? 0x03u : 0x00u),
      0xB0u, 91u, static_cast<std::uint8_t>(b == 2 ? 0x03u : 0x00u),
      0xB0u, 92u, static_cast<std::uint8_t>(b == 3 ? 0x03u : 0x00u),
      0xB0u, 93u, 0x00u,
  };
  for (const auto& ps : open_ports_) {
    if (ps.name.find("Private") == std::string::npos &&
        ps.device_id.find(",0,1") == std::string::npos) {
      continue;
    }
    snd_rawmidi_t* out = nullptr;
    if (snd_rawmidi_open(nullptr, &out, ps.device_id.c_str(), SND_RAWMIDI_NONBLOCK) == 0 && out) {
      (void)snd_rawmidi_write(out, pkt, sizeof(pkt));
      snd_rawmidi_drain(out);
      snd_rawmidi_close(out);
      bank_leds_applied_ = true;
    }
  }
#else
  (void)bank;
#endif
}

void RawMidiInput::restore_qlink_bank_leds() {
#if CRATEBRIDGE_HAVE_ALSA
  if (!bank_leds_applied_) return;
  bank_leds_applied_ = false;
  const std::uint8_t pkt[12] = {
      0xB0u, 90u, 0x03u,
      0xB0u, 91u, 0x00u,
      0xB0u, 92u, 0x00u,
      0xB0u, 93u, 0x00u,
  };
  for (const auto& ps : open_ports_) {
    if (ps.name.find("Private") == std::string::npos &&
        ps.device_id.find(",0,1") == std::string::npos) {
      continue;
    }
    snd_rawmidi_t* out = nullptr;
    if (snd_rawmidi_open(nullptr, &out, ps.device_id.c_str(), SND_RAWMIDI_NONBLOCK) == 0 && out) {
      (void)snd_rawmidi_write(out, pkt, sizeof(pkt));
      snd_rawmidi_drain(out);
      snd_rawmidi_close(out);
    }
  }
#else
  if (bank_leds_applied_) bank_leds_applied_ = false;
#endif
}

void RawMidiInput::close() {
#if CRATEBRIDGE_HAVE_ALSA
  restore_qlink_bank_leds();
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
  std::lock_guard<std::mutex> lock(state_mutex_);
  unmapped_ring_.push_back(entry);
  if (unmapped_ring_.size() > 64) {
    unmapped_ring_.erase(unmapped_ring_.begin());
  }
}

std::vector<MappedEvent> RawMidiInput::parse_port_bytes(PortState& ps,
                                                        const std::uint8_t* data,
                                                        std::size_t len) {
  std::vector<MappedEvent> events;
  bytes_rx_.fetch_add(len);
  if (len > 0 && !ps.first_rx_logged && ps.device_id != "test") {
    ps.first_rx_logged = true;
    std::ostringstream ss;
    ss << "first rx on " << ps.device_id << " (" << ps.name << ") len=" << len << " bytes=";
    const std::size_t show = std::min<std::size_t>(len, 8u);
    for (std::size_t k = 0; k < show; ++k) {
      if (k > 0) ss << ' ';
      ss << hex_byte(data[k]);
    }
    Logger::instance().log(LogLevel::Info, "rawmidi", ss.str());
  }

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
        if (is_identity_reply_sysex(ps.sysex_buf)) {
          // Never log or display device serial/identity bytes.
          push_unmapped("[" + ps.device_id + "] Identity Reply received [redacted]");
        } else {
          std::ostringstream ss;
          ss << "[" << ps.device_id << "] sysex=";
          for (std::size_t k = 0; k < ps.sysex_buf.size(); ++k) {
            if (k > 0) ss << ' ';
            ss << hex_byte(ps.sysex_buf[k]);
          }
          push_unmapped(ss.str());
        }
        ps.sysex_buf.clear();
      } else if (b & 0x80u) {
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

    if (msg_type == 0x90u && d2 > 0u && d1 == 39u) {
      // Full Level button (MPC One G2 note 39 / 0x27) -> Screenshot (before pad range 36..51).
      events.push_back(ControlMap::map(HardwareControlId::FullLevelButton, 1, shift_held_));
    } else if (msg_type == 0x90u && d2 > 0u && is_configured_exit_note(d1)) {
      events.push_back(ControlMap::map(HardwareControlId::MenuButton, 1, shift_held_));
    } else if (msg_type == 0x90u && d2 > 0u && d1 == 0u) {
      // Q-Link/Edit button (note 0 / 0x00) -> toggle Q-Link Bank 1/2 in Stems.
      events.push_back(ControlMap::map(HardwareControlId::QLinkBankToggle, 1, shift_held_));
    } else if (msg_type == 0x90u && d2 > 0u && d1 == 82u) {
      // Play button (note 82 / 0x52).
      events.push_back(ControlMap::map(HardwareControlId::PlayButton, 1, shift_held_));
    } else if (msg_type == 0x90u && d2 > 0u && d1 == 81u) {
      // Stop button (note 81 / 0x51).
      events.push_back(ControlMap::map(HardwareControlId::StopButton, 1, shift_held_));
    } else if ((msg_type == 0x80u || (msg_type == 0x90u && d2 == 0u)) &&
               (d1 == 39u || d1 == 0u || d1 == 58u || d1 == 81u || d1 == 82u ||
                d1 == 111u || is_configured_exit_note(d1))) {
      // Ignore releases for mapped hardware buttons (do not spam unmapped ring).
    } else if (msg_type == 0x90u && d2 > 0u && d1 >= 36u && d1 <= 51u) {
      events.push_back(ControlMap::map(HardwareControlId::Pad,
                                       static_cast<int>(d1 - 36u), shift_held_));
    } else if (d1 >= 84u && d1 <= 87u &&
               ((msg_type == 0x90u && d2 > 0u) || msg_type == 0x80u ||
                (msg_type == 0x90u && d2 == 0u))) {
      int qidx = static_cast<int>(d1 - 84u);
      bool touched = (msg_type == 0x90u && d2 > 0u);
      // Do NOT reset last_qlink_cc on touch/release flicker so reversal ticks
      // are never swallowed; reset only on overlay hide/reopen or unseeded (<0).
      events.push_back(ControlMap::map(HardwareControlId::QLinkTouch,
                                       (qidx << 1) | (touched ? 1 : 0), shift_held_));
    } else if (msg_type == 0xB0u && d1 == 100u) {
      int delta = decode_relative_cc(d2);
      if (delta != 0) {
        events.push_back(ControlMap::map(HardwareControlId::DataEncoderTurn, delta, shift_held_));
      }
    } else if (msg_type == 0x90u && (d1 == 58u || d1 == 111u) && d2 > 0u) {
      events.push_back(ControlMap::map(HardwareControlId::DataEncoderPush, 1, shift_held_));
    } else if (msg_type == 0xB0u && d1 >= 16u && d1 <= 19u) {
      int qidx = static_cast<int>(d1 - 16u);
      const bool is_private = is_private_port_identity(ps.device_id, ps.name);
      if (midi_file_log_enabled()) {
        const std::int64_t now_ms = steady_now_ms();
        if (now_ms - ps.last_cc_log_ms[qidx] >= 100) {
          ps.last_cc_log_ms[qidx] = now_ms;
          std::ostringstream ss;
          ss << "[" << ps.device_id << "] CC" << static_cast<int>(d1)
             << " d2=" << static_cast<int>(d2) << " (0x" << hex_byte(d2) << ")";
          Logger::instance().log(LogLevel::Debug, "rawmidi", ss.str());
        }
      }
      HardwareControlId cid = static_cast<HardwareControlId>(
          static_cast<int>(HardwareControlId::QLink1) + qidx);
      if (is_private) {
        // MPC Private port emits signed two's-complement relative deltas (1..63 / 65..127),
        // matching stock MPC Q-Link rotation and data wheel CC 100.
        private_qlink_seen_ = true;
        int delta = decode_relative_cc(d2);
        if (delta != 0) {
          events.push_back(ControlMap::map(cid, delta, shift_held_));
        }
      } else if (!private_qlink_seen_) {
        // Fallback for Public-only setups where CC 16-19 sweep absolute 0..127.
        if (ps.last_qlink_cc[qidx] < 0) {
          ps.last_qlink_cc[qidx] = static_cast<int>(d2);
        } else {
          int delta = static_cast<int>(d2) - ps.last_qlink_cc[qidx];
          ps.last_qlink_cc[qidx] = static_cast<int>(d2);
          if (delta != 0 && std::abs(delta) <= 16) {
            events.push_back(ControlMap::map(cid, delta, shift_held_));
          }
        }
      }
    } else {
      bool is_private = is_private_port_identity(ps.device_id, ps.name);
      if (msg_type == 0xB0u) {
        const std::int64_t now_ms = steady_now_ms();
        if (now_ms - ps.last_private_log_ms >= 250) {
          ps.last_private_log_ms = now_ms;
          std::ostringstream ss;
          ss << "[" << ps.device_id << "] " << (is_private ? "priv " : "")
             << "CC" << static_cast<int>(d1)
             << " val=" << static_cast<int>(d2) << " (0x" << hex_byte(d2) << ")";
          std::string msg = ss.str();
          push_unmapped(msg);
          Logger::instance().log(LogLevel::Info, "rawmidi", "unmapped " + msg);
        }
      } else {
        std::ostringstream ss;
        if (msg_type == 0x90u || msg_type == 0x80u) {
          ss << "[" << ps.device_id << "] " << (msg_type == 0x80u ? "noteOff=" : "note=")
             << static_cast<int>(d1) << " (0x" << hex_byte(d1) << ") vel=" << static_cast<int>(d2);
        } else if (msg_type == 0xC0u) {
          ss << "[" << ps.device_id << "] PC=" << static_cast<int>(d1)
             << " (0x" << hex_byte(d1) << ")";
        } else {
          ss << "[" << ps.device_id << "] status=0x" << hex_byte(ps.running_status)
             << " d1=" << static_cast<int>(d1);
          if (needed == 2u) ss << " d2=" << static_cast<int>(d2);
        }
        std::string msg = ss.str();
        push_unmapped(msg);
        if (msg_type == 0x90u || msg_type == 0x80u) {
          const std::int64_t now_ms = steady_now_ms();
          if (now_ms - ps.last_note_log_ms >= 50) {
            ps.last_note_log_ms = now_ms;
            Logger::instance().log(LogLevel::Info, "rawmidi", "unmapped " + msg);
          }
        } else if (midi_file_log_enabled()) {
          Logger::instance().log(LogLevel::Debug, "rawmidi", msg);
        }
      }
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
  auto& ps = forwarded_ports_[port_id];
  if (ps.device_id.empty()) {
    ps.device_id = port_id;
    ps.name = is_private_port_identity(port_id, "") ? "Private" : port_id;
  }
  return parse_port_bytes(ps, data, len);
}

void RawMidiInput::reset_forwarded_state() {
  forwarded_ports_.clear();
  private_qlink_seen_ = false;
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
  coalesce_qlink_events(out);
  return out;
#else
  return {};
#endif
}

}  // namespace cratebridge
