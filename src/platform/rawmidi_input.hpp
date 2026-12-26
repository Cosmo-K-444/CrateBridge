#pragma once

#include <atomic>
#include <cstdint>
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
};

// Non-blocking ALSA RawMIDI listener for MPC hardware controls.
// Opens all matching "Virtual RawMIDI" / "Private" input subdevices so
// Diagnostics can show exactly which port carries buttons/encoders/dials.
// Never guesses unverified MPC CC/note/SysEx numbers.
class RawMidiInput {
 public:
  RawMidiInput() = default;
  ~RawMidiInput();

  RawMidiInput(const RawMidiInput&) = delete;
  RawMidiInput& operator=(const RawMidiInput&) = delete;

  static std::vector<RawMidiPortInfo> enumerate_input_ports();

  Error open_preferred();
  void close();
  bool is_open() const;
  std::string active_port_name() const;
  std::vector<std::string> open_port_names() const;
  std::vector<RawMidiPortInfo> discovered_ports() const;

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
  };

  void push_unmapped(const std::string& entry);
  std::vector<MappedEvent> parse_port_bytes(PortState& ps,
                                            const std::uint8_t* data,
                                            std::size_t len);

  std::vector<RawMidiPortInfo> discovered_ports_;
  std::vector<PortState> open_ports_;
  PortState test_port_{nullptr, "test", "test", 0, {0, 0}, 0, false, {}};
  bool shift_held_ = false;
  std::atomic<std::uint64_t> bytes_rx_{0};
  std::atomic<std::uint64_t> msgs_rx_{0};
  mutable std::mutex state_mutex_;
  std::string last_read_error_;
  std::vector<std::string> unmapped_ring_;
};

}  // namespace cratebridge
