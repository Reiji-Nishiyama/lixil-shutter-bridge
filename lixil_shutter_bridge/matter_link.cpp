#include "matter_link.h"

#include <Matter.h>
#include <MatterEndpoints/MatterWindowCovering.h>
#include <app-common/zap-generated/attributes/Accessors.h>
#include <app/server/OnboardingCodesUtil.h>
#include <app/server/Server.h>

#include "config.h"

namespace WC = chip::app::Clusters::WindowCovering;
using chip::DeviceLayer::PlatformMgr;

namespace {

matterlink::Actions actions;
bool running = false;
MatterWindowCovering covers[SHUTTER_COUNT];
bool busy[SHUTTER_COUNT];  // 動作中か、指令の処理待ち。CHIPのロック中にだけ読み書きする

// Matterの指令を直接受け取る。Arduinoライブラリの onOpen / onStop は目標位置から指令を推測するため、
// 全開・全閉の位置で「止める」を受けると「開ける・閉める」と取り違える。そのため使わない
class Delegate : public WC::Delegate {
 public:
  uint8_t index = 0;
  CHIP_ERROR HandleMovement(WC::WindowCoveringType type) override {
    if (type != WC::WindowCoveringType::Lift) return CHIP_ERROR_UNSUPPORTED_CHIP_FEATURE;
    WC::NPercent100ths target;
    WC::Attributes::TargetPositionLiftPercent100ths::Get(mEndpoint, target);
    if (target.IsNull()) return CHIP_ERROR_INCORRECT_STATE;
    const uint16_t t = target.Value();
    if (t != 0 && t != 10000) {
      // Alexaの「停めて」は停止の指令ではなく、途中の位置の指定として届くため、動作中なら停止にする
      if (busy[index]) {
        Serial.printf("[Matter] 動作中に途中の位置(%u%%)が指定されたので停止します\n", t / 100);
        return HandleStopMotion();
      }
      Serial.println("[Matter] 途中の位置は指定できません。全開か全閉だけに対応しています");
      return CHIP_ERROR_INVALID_ARGUMENT;
    }
    return actions.move(index, t == 0) ? CHIP_NO_ERROR : CHIP_ERROR_INCORRECT_STATE;
  }
  CHIP_ERROR HandleStopMotion() override { return actions.stop(index) ? CHIP_NO_ERROR : CHIP_ERROR_INCORRECT_STATE; }
};
Delegate delegates[SHUTTER_COUNT];

struct Lock {
  Lock() { PlatformMgr().LockChipStack(); }
  ~Lock() { PlatformMgr().UnlockChipStack(); }
};

}  // namespace

namespace matterlink {

void begin(uint8_t count, const Actions& a) {
  actions = a;
  for (uint8_t i = 0; i < count; i++) covers[i].begin(0, 0, MatterWindowCovering::ROLLERSHADE_EXTERIOR);
  Matter.begin();
  Lock lock;
  for (uint8_t i = 0; i < count; i++) {
    const chip::EndpointId ep = covers[i].getEndPointId();
    delegates[i].index = i;
    delegates[i].SetEndpoint(ep);
    WC::SetDefaultDelegate(ep, &delegates[i]);
    WC::EndProductTypeSet(ep, WC::EndProductType::kRollerShutter);
    auto status = WC::ConfigStatusGet(ep);
    status.Set(WC::ConfigStatus::kOperational);
    WC::ConfigStatusSet(ep, status);
    WC::ConfigStatusUpdateFeatures(ep);
  }
  running = true;
}

bool started() { return running; }

uint8_t homes() {
  if (!running) return 0;
  Lock lock;
  return chip::Server::GetInstance().GetFabricTable().FabricCount();
}

bool pairingOpen() {
  if (!running) return false;
  Lock lock;
  return chip::Server::GetInstance().GetCommissioningWindowManager().IsCommissioningWindowOpen();
}

void openPairing() {
  if (!running) return;
  Lock lock;
  auto& mgr = chip::Server::GetInstance().GetCommissioningWindowManager();
  if (mgr.IsCommissioningWindowOpen()) return;
  const CHIP_ERROR err =
      mgr.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(300), chip::CommissioningWindowAdvertisement::kDnssdOnly);
  if (err != CHIP_NO_ERROR) Serial.printf("[Matter] ペアリングを開始できません: %" CHIP_ERROR_FORMAT "\n", err.Format());
}

// Matter.decommission() はWi-FiなどのNVSも消すことがあるので使わず、ホームの登録だけを消す
void removeAll() {
  if (!running) return;
  Lock lock;
  chip::Server::GetInstance().GetFabricTable().DeleteAllFabrics();
}

String manualCode() { return Matter.getManualPairingCode(); }

String qrPayload() {
  if (!running) return "";
  Lock lock;
  char buf[64] = "";
  chip::MutableCharSpan span(buf);
  if (GetQRCode(span, chip::RendezvousInformationFlags(chip::RendezvousInformationFlag::kOnNetwork)) != CHIP_NO_ERROR) return "";
  return String(span.data(), span.size());
}

void update(uint8_t index, uint8_t closedPercent, Position::Motion motion, bool pending) {
  if (!running) return;
  const chip::EndpointId ep = covers[index].getEndPointId();
  const uint16_t pos = closedPercent * 100;
  const auto state = motion == Position::Opening   ? WC::OperationalState::MovingUpOrOpen
                     : motion == Position::Closing ? WC::OperationalState::MovingDownOrClose
                                                   : WC::OperationalState::Stall;
  Lock lock;
  busy[index] = pending || motion != Position::Idle;
  WC::NPercent100ths current, target;
  WC::Attributes::CurrentPositionLiftPercent100ths::Get(ep, current);
  WC::Attributes::TargetPositionLiftPercent100ths::Get(ep, target);
  if (current.IsNull() || current.Value() != pos) WC::LiftPositionSet(ep, WC::NPercent100ths(pos));
  // 指令の受け付け中に目標を書き換えると、届いたばかりの指令を消してしまう
  if (!pending) {
    const uint16_t goal = motion == Position::Opening ? 0 : motion == Position::Closing ? 10000 : pos;
    if (target.IsNull() || target.Value() != goal)
      WC::Attributes::TargetPositionLiftPercent100ths::Set(ep, WC::NPercent100ths(goal));
  }
  if (WC::OperationalStateGet(ep, WC::OperationalStatus::kLift) != state)
    WC::OperationalStateSet(ep, WC::OperationalStatus::kLift, state);
}

}  // namespace matterlink
