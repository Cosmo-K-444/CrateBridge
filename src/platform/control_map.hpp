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
  PlayStopAudition,   // Play / Stop toggle
  PlayAudition,       // Hardware Play button (Note 82)
  StopAudition,       // Hardware Stop button (Note 81)
  ToggleWarp,         // SHIFT + Play/Stop
  TriggerPad,         // Pads 1-16 (audition first 16 visible files, or Kit Builder pads)
  AdjustSeekOffset,   // Q-Link 1
  AdjustTargetBpm,    // Q-Link 2
  AdjustPitchSemi,    // Q-Link 3
  AdjustPreviewVol,   // Q-Link 4
  QLinkTouch,         // Capacitive touch Notes 84-87: (idx << 1) | (pressed ? 1 : 0)
  ToggleQLinkBank,    // Hardware Q-Link/Edit button (Note 0) -> Bank 1/2 in Stems
  ExitOverlay,        // Hardware Menu button (Note 52) -> request_exit()
  TakeScreenshot,     // Hardware Full Level button (Note 39) -> trigger_screenshot()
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
  PlayButton,
  StopButton,
  Pad,
  QLink1,
  QLink2,
  QLink3,
  QLink4,
  QLinkTouch,
  QLinkBankToggle,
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
