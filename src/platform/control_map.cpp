#include "platform/control_map.hpp"

namespace cratebridge {

MappedEvent ControlMap::map(HardwareControlId control, int value, bool shift) {
  MappedEvent ev;
  ev.shift = shift;
  ev.value = value;
  switch (control) {
    case HardwareControlId::DataEncoderTurn:
      ev.action = ControlAction::ScrollList;
      break;
    case HardwareControlId::DataEncoderPush:
      ev.action = ControlAction::OpenOrSelect;
      break;
    case HardwareControlId::CursorUp:
      ev.action = ControlAction::MoveSelection;
      ev.value = -1;
      break;
    case HardwareControlId::CursorDown:
      ev.action = ControlAction::MoveSelection;
      ev.value = 1;
      break;
    case HardwareControlId::CursorLeft:
      ev.action = ControlAction::MoveSelection;
      ev.value = -1;
      break;
    case HardwareControlId::CursorRight:
      ev.action = ControlAction::MoveSelection;
      ev.value = 1;
      break;
    case HardwareControlId::Plus:
      ev.action = ControlAction::StepFolder;
      ev.value = 1;
      break;
    case HardwareControlId::Minus:
      ev.action = ControlAction::StepFolder;
      ev.value = -1;
      break;
    case HardwareControlId::PlayStop:
      ev.action = shift ? ControlAction::ToggleWarp : ControlAction::PlayStopAudition;
      break;
    case HardwareControlId::PlayButton:
      ev.action = ControlAction::PlayAudition;
      break;
    case HardwareControlId::StopButton:
      ev.action = ControlAction::StopAudition;
      break;
    case HardwareControlId::Pad:
      if (value >= 0 && value < 16) {
        ev.action = ControlAction::TriggerPad;
      }
      break;
    case HardwareControlId::QLink1:
      ev.action = ControlAction::AdjustSeekOffset;
      break;
    case HardwareControlId::QLink2:
      ev.action = ControlAction::AdjustTargetBpm;
      break;
    case HardwareControlId::QLink3:
      ev.action = ControlAction::AdjustPitchSemi;
      break;
    case HardwareControlId::QLink4:
      ev.action = ControlAction::AdjustPreviewVol;
      break;
    case HardwareControlId::QLinkTouch:
      ev.action = ControlAction::QLinkTouch;
      break;
    case HardwareControlId::QLinkBankToggle:
      ev.action = ControlAction::ToggleQLinkBank;
      break;
    case HardwareControlId::MenuButton:
      ev.action = ControlAction::ExitOverlay;
      break;
    case HardwareControlId::FullLevelButton:
      ev.action = ControlAction::TakeScreenshot;
      break;
  }
  return ev;
}

PlatformHardwareProfile ControlMap::mpc_one_g2_profile() {
  return {"MPC One G2", 4, 64, false, false, false, false};
}

PlatformHardwareProfile ControlMap::mpc_live_iii_profile() {
  return {"MPC Live III", 8, 128, true, true, true, true};
}

}  // namespace cratebridge
