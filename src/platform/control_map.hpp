#pragma once

#include <cstdint>
#include <string>

namespace cratebridge {

// Baseline control map shared safely across MPC One G2 and MPC Live III (D6).
// Touchscreen stays primary.
enum class ControlAction {
  None,
  ScrollList,         // Data encoder turn (delta +/-)
  OpenOrSelect,       // Data encoder push
  MoveSelection,      // Cursor arrows
  StepFolder,         // + / - buttons
  PlayStopAudition,   // Play / Stop button
  ToggleWarp,         // SHIFT + Play/Stop
  TriggerPad,         // Pads 1-16 (audition first 16 visible files, or Kit Builder pads)
  AdjustSeekOffset,   // Q-Link 1
  AdjustTargetBpm,    // Q-Link 2
  AdjustPitchSemi,    // Q-Link 3
  AdjustPreviewVol,   // Q-Link 4
  QLinkTouch,         // Capacitive touch Notes 84-87: (idx << 1) | (pressed ? 1 : 0)
  ExitOverlay,        // Hardware Menu button -> request_exit()
  TakeScreenshot,     // Hardware Full Level button (Note 116) -> trigger_screenshot()
};

enum class HardwareControlId {
  DataEncoderTurn,
  DataEncoderPush,
  CursorUp,
  CursorDown,
  CursorLeft,
  CursorRight,
  Plus,
  Minus,
  PlayStop,
  Pad,
  QLink1,
  QLink2,
  QLink3,
  QLink4,
  QLinkTouch,
  MenuButton,
  FullLevelButton,
};

struct MappedEvent {
  ControlAction action = ControlAction::None;
  int value = 0;         // delta, pad index (0..15), or Q-Link delta
  bool shift = false;
};

struct PlatformHardwareProfile {
  std::string model_name;
  int ram_gb = 4;
  int internal_gb = 64;
  bool has_sata_bay = false;
  bool has_mpce_pads = false;
  bool has_step_buttons_16 = false;
  bool has_touch_strip = false;
};

class ControlMap {
 public:
  static MappedEvent map(HardwareControlId control, int value, bool shift);
  static PlatformHardwareProfile mpc_one_g2_profile();
  static PlatformHardwareProfile mpc_live_iii_profile();
};

}  // namespace cratebridge
