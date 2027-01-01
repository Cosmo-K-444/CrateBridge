#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "platform/control_map.hpp"

namespace cratebridge {

struct RawMidiPortInfo {
  std::string device_id;
  std::string name;
  bool preferred_mpc_private = false;
  std::string status;  // "open", "busy", or error description
};

// Non-blocking ALSA RawMIDI listener for MPC hardware controls.
// Opens all matching MPC / Virtual RawMIDI / Private input subdevices so
// Diagnostics shows whichever port emits bytes. Never guesses unverified
// dial/button mappings and redacts MIDI Identity Reply serial payloads.
class RawMidiInput {
 public:
  RawMidiInput() = default;
  ~RawMidiInput();

  RawMidiInput(const RawMidiInput&) = delete;
  RawMidiInput& operator=(const RawMidiInput&) = delete;

  static std::vector<RawMidiPortInfo> enumerate_input_ports();
  static bool is_matching_mpc_port_name(const std::string& pname);
  static bool is_identity_reply_sysex(const std::vector<std::uint8_t>& buf);

  Error open_preferred();
  void close();
  bool is_open() const;
  std::string active_port_name() const;
  std::vector<std::string> open_port_names() const;
  std::vector<RawMidiPortInfo> discovered_ports() const;

  // Sends standard MIDI Universal Device Inquiry (F0 7E 7F 06 01 F7)
  // to matching output subdevices (no proprietary Akai SysEx guesses).
  Error send_identity_inquiry();

  // Standalone Q-Link Bank LED control on MPC Private output (CC 90..93).
  void set_qlink_bank_leds(int bank);
  void restore_qlink_bank_leds();

  std::uint64_t bytes_rx() const { return bytes_rx_.load(); }
  std::uint64_t msgs_rx() const { return msgs_rx_.load(); }
  std::string last_read_error() const;

  // Drains pending MIDI bytes across all opened ports and returns Q9 MappedEvents.
  std::vector<MappedEvent> poll_events();

  // Pure parser helpers (unit-testable on any host without ALSA).
  std::vector<MappedEvent> feed_bytes(const std::uint8_t* data, std::size_t len);
  std::vector<MappedEvent> feed_bytes_from(const std::string& port_id,
                                           const std::uint8_t* data,
                                           std::size_t len);
  // Clears per-port forwarded overlay MIDI parser and Q-Link delta state.
  void reset_forwarded_state();
  static int decode_relative_cc(std::uint8_t d2);
  static void coalesce_qlink_events(std::vector<MappedEvent>& events);

  // Recent unmapped MIDI messages for the Diagnostics view.
  std::vector<std::string> recent_unmapped(std::size_t max_count = 16) const;

 private:
  struct PortState {
    void* handle = nullptr;  // snd_rawmidi_t* when CRATEBRIDGE_HAVE_ALSA == 1
    std::string device_id;
    std::string name;
    std::uint8_t running_status = 0;
    std::uint8_t data[2]{};
    std::size_t data_pos = 0;
    bool in_sysex = false;
    std::vector<std::uint8_t> sysex_buf;
    int last_qlink_cc[4] = {-1, -1, -1, -1};
    std::int64_t last_cc_log_ms[4] = {0, 0, 0, 0};
    std::int64_t last_private_log_ms = 0;
    std::int64_t last_note_log_ms = 0;
    bool first_rx_logged = false;
  };

  void push_unmapped(const std::string& entry);
  std::vector<MappedEvent> parse_port_bytes(PortState& ps,
                                            const std::uint8_t* data,
                                            std::size_t len);

  std::vector<RawMidiPortInfo> discovered_ports_;
  std::vector<PortState> open_ports_;
  PortState test_port_{nullptr, "test", "test", 0, {0, 0}, 0, false, {}, {-1, -1, -1, -1}, {0, 0, 0, 0}, 0, 0, false};
  std::map<std::string, PortState> forwarded_ports_;
  bool private_qlink_seen_ = false;
  bool shift_held_ = false;
  std::atomic<std::uint64_t> bytes_rx_{0};
  std::atomic<std::uint64_t> msgs_rx_{0};
  bool bank_leds_applied_ = false;
  mutable std::mutex state_mutex_;
  std::string last_read_error_;
  std::vector<std::string> unmapped_ring_;
};

}  // namespace cratebridge
