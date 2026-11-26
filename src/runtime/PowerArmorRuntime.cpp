#include "runtime/PowerArmorRuntime.h"

#include "PowerArmorData.h"
#include "runtime/FrameScene.h"
#include "runtime/Transforms.h"

#include <RPS/Runtime/SavedForm.h>

#include <chrono>
#include <numbers>
#include <vector>

namespace rock_pa_interactions
{
    namespace
    {
        namespace api = rock::api;
        namespace pa = power_armor;
        using geo::Frame;
        using geo::Vec3;

        const pa::Profile& profile = pa::authored::profile;

        // Hand index used throughout this file: 0 is the right hand, 1 the left.
        constexpr api::Hand kHandSide[]{ api::Hand::Right, api::Hand::Left };

        // Discovery
        constexpr float kDiscoveryRadius = 500.0f;     // frames are tracked within this distance of the player (game units)
        constexpr double kHandsAwayDistance = 500.0;   // a frame is dropped when every tracked hand is farther than this from its wheel
        constexpr int kRememberedChecksPerFrame = 4;   // saved open frames re-checked per frame
        constexpr int kCellReferencesPerFrame = 64;    // cell references checked per frame
        constexpr double kRescanDelaySeconds = 2.0;    // pause between full passes over the cell
        constexpr double kMaxStepSeconds = 0.1;        // longest frame time counted against that pause
        constexpr std::uint32_t kPlayerFormId = 0x14;

        // Hands
        constexpr std::uint32_t kGripButton = 2;       // OpenVR k_EButton_Grip
        constexpr std::uint32_t kMaxButtonAgeMs = 100; // an older button sample counts as unavailable
        constexpr double kRimGrabReach = 8.0;          // palm to rim, in wheel units (game units divided by the frame's scale)
        constexpr double kCloseControlRange = 80.0;    // palm to a close control (frame units): the close indicator shows
        constexpr double kCloseControlReach = 14.0;    // ... and the grip can grab it
        constexpr double kGripHoldTolerance = 32.0;    // game units the palm may drift from its grip point before the wheel lets go
        constexpr std::uint32_t kLeaseFrames = 2;      // ROCK leases are renewed every frame and lapse after this many
        constexpr std::int32_t kHandVisualPriority = 450;
        constexpr std::uint32_t kAllFingerJoints = 0x7FFF;  // bits for the 15 finger joints

        // Logging
        constexpr std::uint32_t kDiagnosticIntervalFrames = 600;
        constexpr std::uint64_t kFailureLogIntervalFrames = 180;
        constexpr std::uint32_t kPoseCostSamples = 300;

        // Co-save record holding the form IDs of open frames.
        constexpr std::uint32_t kOpenedRecordType = 0x504F4150;  // 'PAOP'
        // Version 2: a u32 count, then each frame reference as a saved form
        // (plugin and local ID). Version 1 held raw form IDs, resolved through F4SE.
        constexpr std::uint32_t kOpenedRecordVersion = 2;
        constexpr std::uint32_t kOpenedRecordVersionRawIds = 1;
        // Frames dropped on a load are named one by one up to this many.
        constexpr std::uint32_t kDroppedLogLines = 8;
        namespace saved_forms = RPS::Runtime::SavedForms;
        using SavedFormDirectory = saved_forms::EngineFormDirectory<RE::TESDataHandler, RE::TESForm>;

        // ROCK flags are enum classes; bits() turns any number of them into one mask.
        template <class... Flags>
        [[nodiscard]] constexpr std::uint32_t bits(Flags... flags) noexcept
        {
            return (0u | ... | static_cast<std::uint32_t>(flags));
        }

        using ContextFlag = api::animation::AnimationPhaseContextFlag;
        constexpr std::uint32_t kRequiredContext = bits(
            ContextFlag::RockEnabled, ContextFlag::ProviderReady, ContextFlag::SkeletonReady, ContextFlag::VisualWritesAllowed);
        constexpr std::uint32_t kBlockingContext = bits(ContextFlag::MenuBlocking, ContextFlag::ConfigBlocking);

        // True when a ROCK sample belongs to this frame's world, skeleton and provider and was
        // taken this frame or the one before.
        template <class Sample>
        [[nodiscard]] bool isCurrent(const Sample& sample, const api::animation::AnimationPhaseContext& context) noexcept
        {
            return sample.worldGeneration == context.worldGeneration &&
                   sample.skeletonGeneration == context.skeletonGeneration &&
                   sample.providerGeneration == context.providerGeneration &&
                   sample.frameIndex <= context.frameIndex &&
                   context.frameIndex - sample.frameIndex <= 1;
        }

        template <class Request>
        void stampGenerations(Request& request, const api::animation::AnimationPhaseContext& context) noexcept
        {
            request.worldGeneration = context.worldGeneration;
            request.skeletonGeneration = context.skeletonGeneration;
            request.providerGeneration = context.providerGeneration;
        }

        [[nodiscard]] double degrees(double radians) noexcept
        {
            return radians * 180.0 / std::numbers::pi;
        }
    }

    PowerArmorRuntime& PowerArmorRuntime::get() noexcept
    {
        static PowerArmorRuntime runtime;
        return runtime;
    }

    // ---------------------------------------------------------------------------------------
    // Binding to ROCK
    // ---------------------------------------------------------------------------------------

    void PowerArmorRuntime::connect() noexcept
    {
        if (callbackToken_) {
            return;
        }
        try {
            if (!FrameScene::engineAvailable() || !PowerArmorCollision::engineAvailable()) {
                return;
            }
            const auto module = GetModuleHandleA("ROCK.dll");
            const auto query = module ?
                reinterpret_cast<api::QueryInterfaceV1>(GetProcAddress(module, api::kQueryExportName)) :
                nullptr;
            auto status = client_.connect(query, "ROCK_PowerArmor_Interactions");
            if (status != api::Status::Ok) {
                return;
            }

            const api::core::Api* coreApi{};
            api::animation::PhaseCallbackRegistration phases{};
            phases.callback = animationCallback;
            phases.userData = this;
            phases.phaseMask = api::animation::phaseBit(api::animation::AnimationPhase::BeforeRock) |
                               api::animation::phaseBit(api::animation::AnimationPhase::AfterRock);

            using namespace api;
            const bool bound =
                (status = client_.acquire(bits(core::Permission::Read), coreApi)) == Status::Ok &&
                (status = client_.acquire(bits(hands::Permission::Read), handsApi_)) == Status::Ok &&
                (status = client_.acquire(bits(input::Permission::Read, input::Permission::Write), inputApi_)) == Status::Ok &&
                (status = client_.acquire(bits(grab::Permission::Read), grabApi_)) == Status::Ok &&
                (status = client_.acquire(
                     bits(animation::Permission::Read, animation::Permission::Write, animation::Permission::Callbacks),
                     animationApi_)) == Status::Ok &&
                (status = client_.acquire(bits(touch::Permission::Read, touch::Permission::Write), touchApi_)) == Status::Ok &&
                (status = client_.acquire(bits(collision::Permission::Read), collisionApi_)) == Status::Ok &&
                (status = animationApi_->registerAnimationPhaseCallback(client_.owner(), &phases, &callbackToken_)) == Status::Ok;
            if (!bound) {
                logger::error("Power armor interaction bind rejected status={}", static_cast<unsigned>(status));
                (void)client_.close();
                return;
            }
            logger::info("Power armor wheel ready: one/two hands; {} source bones; wheel opening and {} close controls, no activation/equip",
                profile.bones.size(), profile.closeControls.size());
        } catch (const std::exception& error) {
            logger::error("Power armor bind: {}", error.what());
        } catch (...) {
            logger::error("Power armor bind failed");
        }
    }

    void PowerArmorRuntime::dataReady() noexcept
    {
        dataReady_.store(true);
        connect();
    }

    void PowerArmorRuntime::invalidate() noexcept
    {
        epoch_.fetch_add(1);
    }

    void PowerArmorRuntime::revert() noexcept
    {
        for (auto& id : opened_) {
            id.store(0);
        }
        invalidate();
    }

    // ---------------------------------------------------------------------------------------
    // Animation phase callback
    // ---------------------------------------------------------------------------------------

    void ROCK_CALL PowerArmorRuntime::animationCallback(const Context* context, void* self) noexcept
    {
        if (!context || !self) {
            return;
        }
        auto& runtime = *static_cast<PowerArmorRuntime*>(self);
        try {
            runtime.onAnimationPhase(*context);
        } catch (const std::exception& error) {
            logger::error("Power armor interaction: {}", error.what());
            runtime.clear(true);
        } catch (...) {
            logger::error("Power armor interaction failed");
            runtime.clear(true);
        }
    }

    void PowerArmorRuntime::onAnimationPhase(const Context& context)
    {
        using Phase = api::animation::AnimationPhase;
        if (context.phase != Phase::BeforeRock && context.phase != Phase::AfterRock) {
            return;
        }

        // One diagnostic snapshot every kDiagnosticIntervalFrames BeforeRock calls, early
        // rejections included. clear() must not reset this countdown, or a frame rejected
        // every time would flood the log.
        diagnoseThisFrame_ = context.phase == Phase::BeforeRock && diagnosticCountdown_ == 0;
        if (context.phase == Phase::BeforeRock) {
            diagnosticCountdown_ = diagnoseThisFrame_ ? kDiagnosticIntervalFrames : diagnosticCountdown_ - 1;
        }

        if (!dataReady_.load() || !callbackToken_) {
            logAdmission("data-not-ready", context);
            return;
        }

        // A save was loaded, or ROCK's world, skeleton or provider changed: start over.
        const std::array<std::uint32_t, 3> generations{
            context.worldGeneration, context.skeletonGeneration, context.providerGeneration
        };
        if (seenEpoch_ != epoch_.load() || generations != generations_) {
            clear(false);
            seenEpoch_ = epoch_.load();
            generations_ = generations;
        }

        // Menus, ROCK's configuration mode or a ROCK that is not ready: let go of everything.
        if ((context.flags & kRequiredContext) != kRequiredContext || (context.flags & kBlockingContext)) {
            logAdmission("context-blocked", context);
            clear(true);
            return;
        }

        if (context.phase == Phase::AfterRock) {
            afterRock(context);
        } else {
            beforeRock(context);
        }
    }

    // ---------------------------------------------------------------------------------------
    // BeforeRock: discovery, hands, grabbing and turning
    // ---------------------------------------------------------------------------------------

    void PowerArmorRuntime::beforeRock(const Context& context)
    {
        // A player wearing power armor has armored hands: no frame interaction at all, but
        // frames already being driven keep animating.
        api::grab::ReferenceQuery player{};
        player.referenceFormId = kPlayerFormId;
        stampGenerations(player, context);
        api::grab::PowerArmorTarget playerArmor{};
        const auto status = grabApi_->queryPowerArmorTarget(client_.owner(), &player, &playerArmor);
        if (status != api::Status::Ok || !(playerArmor.flags & bits(api::grab::TargetDetailFlag::PowerArmorClassification))) {
            logAdmission("player-classification", context, status, playerArmor.flags);
            clear(true);
            return;
        }
        const bool normalHands = !(playerArmor.flags & bits(api::grab::TargetDetailFlag::PowerArmorActor));
        if (!normalHands) {
            logAdmission("player-in-power-armor", context, status, playerArmor.flags);
            clearHand(0);
            clearHand(1);
        }

        // Once per game frame.
        if (lastFrame_ == context.frameIndex) {
            logAdmission("duplicate-frame", context);
            return;
        }
        lastFrame_ = context.frameIndex;
        scanDelaySeconds_ -= std::clamp(static_cast<double>(context.deltaSeconds), 0.0, kMaxStepSeconds);
        scan();
        logAdmission("scan-complete", context, status, playerArmor.flags);

        const auto hands = readHands(context, normalHands);
        const auto candidates = updateArmors(context, hands, normalHands);
        updateGrips(context, hands, candidates);
        turnWheels(hands, candidates);
    }

    // Reads both hands. A hand can interact when ROCK tracks it this frame, its grip button
    // was sampled recently, it is not holding or carrying anything, and no other mod
    // suppresses its input.
    PowerArmorRuntime::HandInputs PowerArmorRuntime::readHands(const Context& context, bool normalHands)
    {
        using api::grab::HandInteractionFlag;
        using api::grab::HandInteractionPhase;

        HandInputs inputs;
        for (int h = 0; h < 2; ++h) {
            auto& hand = hands_[h];
            const auto side = kHandSide[h];
            const auto owner = client_.owner();
            api::hands::HandFrame tracked{};
            api::input::RawWandButtonState button{};
            api::grab::HandInteractionState interaction{};
            api::input::HandInputSuppressionState suppression{};

            // Each read runs only when the previous checks passed.
            bool valid =
                normalHands &&
                handsApi_->getHandFrame(owner, side, &tracked) == api::Status::Ok &&
                (tracked.flags & bits(api::hands::HandFrameFlag::Valid)) &&
                isCurrent(tracked.sample, context) &&
                inputApi_->getRawWandButtonState(owner, side, kGripButton, &button) == api::Status::Ok &&
                button.available &&
                button.sampleAgeMilliseconds <= kMaxButtonAgeMs &&
                grabApi_->getHandInteractionState(owner, side, &interaction) == api::Status::Ok &&
                isCurrent(interaction, context) &&
                (interaction.flags & bits(HandInteractionFlag::Valid)) &&
                (interaction.phase == HandInteractionPhase::Idle || interaction.phase == HandInteractionPhase::Touching) &&
                !(interaction.flags & bits(HandInteractionFlag::RockGripActive, HandInteractionFlag::TouchGrab,
                                           HandInteractionFlag::NativeWeaponCarry)) &&
                inputApi_->getHandInputSuppressionState(owner, side, &suppression) == api::Status::Ok &&
                !(suppression.effectiveFlags & ~suppression.callerFlags);  // suppressed by someone else

            const auto frame = valid ? transforms::read(tracked.transform) : std::nullopt;
            valid = frame.has_value();
            inputs.valid[h] = valid;
            inputs.pressed[h] = valid && button.held && !hand.buttonDown;
            hand.buttonDown = valid ? static_cast<bool>(button.held) : true;

            if (diagnoseThisFrame_) {
                logger::info("Power armor hand={} valid={} rawFlags={:X} rawFrame={} rawGenerations={}/{}/{} buttonAvailable={} buttonAgeMs={} grabPhase={} grabFlags={:X} grabFrame={} suppression={:X}/{:X} target={:08X}",
                    h, valid, tracked.flags, tracked.sample.frameIndex, tracked.sample.worldGeneration, tracked.sample.skeletonGeneration,
                    tracked.sample.providerGeneration, button.available, button.sampleAgeMilliseconds, static_cast<unsigned>(interaction.phase),
                    interaction.flags, interaction.frameIndex, suppression.effectiveFlags, suppression.callerFlags, interaction.targetFormId);
            }

            if (!valid) {
                clearHand(h);
                continue;
            }
            hand.tracked = *frame;
            inputs.palms[h] = geo::point(*frame, geo::palmPoint(pa::grip(profile, h != 0)));
            // A frame the hand touches is tracked even if the cell scan has not reached it.
            consider(interaction.targetFormId);
            if (hand.armor >= 0 && !hand.buttonDown) {
                logger::info("Power armor wheel hand released ref={:08X} hand={}", armors_[hand.armor].referenceFormId, h);
                clearHand(h);
            }
        }
        return inputs;
    }

    // Checks every tracked frame, advances its opening or closing motion, and finds for each
    // free hand the nearest wheel rim and the nearest close control.
    PowerArmorRuntime::Candidates PowerArmorRuntime::updateArmors(
        const Context& context, const HandInputs& hands, bool normalHands)
    {
        Candidates candidates;
        candidates.rimDistance = { kRimGrabReach, kRimGrabReach };
        candidates.closeDistance = { kCloseControlRange, kCloseControlRange };

        for (std::size_t i = 0; i < armors_.size(); ++i) {
            auto& armor = armors_[i];
            armor.admitted = false;
            if (!armor.referenceFormId) {
                continue;
            }

            FrameScene scene{ armor.referenceFormId, armor.wheel, FrameScene::Purpose::Inspect };
            const auto fault = scene.resolveGuarded();
            if (fault || !scene.valid()) {
                if (context.frameIndex >= nextFailureLogFrame_) {
                    logger::warn("Power armor discovery binding rejected ref={:08X} stage={} {} fault={:08X}",
                        armor.referenceFormId, scene.failure(), scene.failureDetail(), fault.value_or(0));
                    nextFailureLogFrame_ = context.frameIndex + kFailureLogIntervalFrames;
                }
                clearHandsOn(i);
                armor = {};
                continue;
            }

            // The game is using or has blocked this frame (someone entering it, a quest...).
            if (!nativeAllowsInteraction(armor, context)) {
                if (armor.manual) {
                    logger::info("Power armor yielded to native use/block ref={:08X}", armor.referenceFormId);
                }
                forget(armor.referenceFormId);
                armor.manual = false;
                armor.collision.reset();
                armor.wheel = {};
                clearHandsOn(i);
                continue;
            }

            // A new 3D (cell reload, model change): start again from the saved state.
            if (armor.rootIdentity != scene.rootIdentity()) {
                clearHandsOn(i);
                armor.collision.reset();
                armor.rootIdentity = scene.rootIdentity();
                armor.wheel = {};
                armor.manual = isRemembered(armor.referenceFormId);
                if (armor.manual) {
                    armor.wheel.restoreOpen(profile.travel);
                }
            }

            // Stop tracking a frame no hand is near.
            bool handNearby = false;
            for (int h = 0; h < 2; ++h) {
                if (hands.valid[h] && mechanism::length(hands.palms[h] - scene.closedWheel().position) < kHandsAwayDistance) {
                    handNearby = true;
                }
            }
            if (!handNearby && normalHands && (hands.valid[0] || hands.valid[1])) {
                clearHandsOn(i);
                armor = {};
                continue;
            }

            armor.admitted = true;
            candidates.closedWheel[i] = scene.closedWheel();
            candidates.liveWheel[i] = scene.liveWheel();

            const auto phaseBefore = armor.wheel.phase();
            armor.wheel.tick(context.deltaSeconds, profile.openingSeconds);
            if (phaseBefore == pa::Phase::Opening && armor.wheel.phase() == pa::Phase::Open) {
                logger::info("Power armor held open ref={:08X}; player entry not requested", armor.referenceFormId);
            }

            const auto& liveWheel = scene.liveWheel();

            // An open frame can be closed from the nearest of its close controls.
            if (armor.wheel.phase() == pa::Phase::Open) {
                for (int h = 0; h < 2; ++h) {
                    if (!hands.valid[h] || hands_[h].armor >= 0) {
                        continue;
                    }
                    for (const auto& point : scene.closeControls()) {
                        const auto distance = mechanism::length(hands.palms[h] - point) / liveWheel.scale;
                        if (distance < candidates.closeDistance[h]) {
                            candidates.closeArmor[h] = static_cast<int>(i);
                            candidates.closeDistance[h] = distance;
                            candidates.closePoint[h] = point;
                        }
                    }
                }
            }

            // A closed frame's wheel can be grabbed on its rim.
            if (armor.wheel.phase() != pa::Phase::Turning) {
                continue;
            }
            for (int h = 0; h < 2; ++h) {
                if (!hands.valid[h] || hands_[h].armor >= 0) {
                    continue;
                }
                const auto contact = pa::rim(profile, geo::localPoint(liveWheel, hands.palms[h]));
                if (!contact) {
                    continue;
                }
                const auto distance = mechanism::length(hands.palms[h] - geo::point(liveWheel, *contact)) / liveWheel.scale;
                if (distance < candidates.rimDistance[h]) {
                    candidates.rimArmor[h] = static_cast<int>(i);
                    candidates.rimDistance[h] = distance;
                    candidates.rimContact[h] = *contact;
                }
            }
        }
        return candidates;
    }

    // Per hand: offer and grab the close control, offer and grab a wheel rim, or keep holding.
    void PowerArmorRuntime::updateGrips(const Context& context, const HandInputs& hands, const Candidates& candidates)
    {
        for (int h = 0; h < 2; ++h) {
            auto& hand = hands_[h];
            if (!hands.valid[h]) {
                continue;
            }

            // Free hand near an open frame's close control and no rim: show the indicator,
            // and start closing on a grip press within reach.
            if (hand.armor < 0 && candidates.closeArmor[h] >= 0 && candidates.rimArmor[h] < 0) {
                auto& armor = armors_[candidates.closeArmor[h]];
                if (armor.wheel.phase() != pa::Phase::Open) {
                    clearHand(h);
                    continue;
                }
                const bool inReach = candidates.closeDistance[h] <= kCloseControlReach;
                if (!leaseTouch(h, armor, candidates.closePoint[h], false, context, inReach)) {
                    clearHand(h);
                    continue;
                }
                if (inReach && hands.pressed[h] && leaseTouch(h, armor, candidates.closePoint[h], true, context) &&
                    armor.wheel.close()) {
                    armor.manual = true;
                    forget(armor.referenceFormId);
                    logger::info("Power armor close control grabbed ref={:08X} hand={}; reversing opening motion",
                        armor.referenceFormId, h);
                }
                continue;
            }

            // Free hand near a rim: show the indicator, and grab the wheel on a grip press.
            if (hand.armor < 0) {
                const auto i = candidates.rimArmor[h];
                if (i < 0) {
                    clearHand(h);
                    continue;
                }
                auto& armor = armors_[i];
                if (!leaseTouch(h, armor, geo::point(candidates.liveWheel[i], candidates.rimContact[h]), false, context)) {
                    clearHand(h);
                    continue;
                }
                if (hands.pressed[h] && armor.wheel.grab(h, geo::localPoint(candidates.closedWheel[i], hands.palms[h]))) {
                    hand.armor = i;
                    hand.contact = candidates.rimContact[h];
                    armor.manual = true;
                    logger::info("Power armor wheel grabbed ref={:08X} hand={} angle={:.1f}",
                        armor.referenceFormId, h, degrees(armor.wheel.angle()));
                }
            }

            // Holding hand: keep the lease while the palm stays near its grip point.
            if (hand.armor >= 0) {
                const auto i = hand.armor;
                auto& armor = armors_[i];
                const auto gripPoint = geo::point(candidates.liveWheel[i], hand.contact);
                if (!armor.admitted || mechanism::length(hands.palms[h] - gripPoint) > kGripHoldTolerance ||
                    !leaseTouch(h, armor, gripPoint, true, context)) {
                    clearHand(h);
                }
            }
        }
    }

    // Turns each held wheel by the holding hands' average motion around its axis. A wheel
    // turned all the way unlocks the frame, which then opens on its own.
    void PowerArmorRuntime::turnWheels(const HandInputs& hands, const Candidates& candidates)
    {
        for (std::size_t i = 0; i < armors_.size(); ++i) {
            auto& armor = armors_[i];
            if (!armor.referenceFormId || !armor.admitted || !armor.manual || armor.wheel.phase() != pa::Phase::Turning) {
                continue;
            }
            // Hand positions in the closed wheel's frame, never in the turning one.
            std::array<Vec3, 2> input{};
            for (int h = 0; h < 2; ++h) {
                if (hands_[h].armor == static_cast<int>(i)) {
                    input[h] = geo::localPoint(candidates.closedWheel[i], hands.palms[h]);
                }
            }
            if (armor.wheel.move(input, profile.travel)) {
                if (remember(armor.referenceFormId)) {
                    logger::info("Power armor wheel unlocked ref={:08X}; opening source segment 1.0..2.8s", armor.referenceFormId);
                } else {
                    logger::error("Power armor open-state capacity reached; frame {:08X} not opened", armor.referenceFormId);
                    armor.wheel = {};
                    armor.manual = false;
                }
            }
            for (int h = 0; h < 2; ++h) {
                if (hands_[h].armor == static_cast<int>(i) && !armor.wheel.held(h)) {
                    clearHand(h);
                }
            }
        }
    }

    // ---------------------------------------------------------------------------------------
    // AfterRock: pose, collision and hand placement
    // ---------------------------------------------------------------------------------------

    void PowerArmorRuntime::afterRock(const Context& context)
    {
        // lastFrame_ equals this frame only when BeforeRock passed the player check this frame.
        const bool anyDriven = std::any_of(armors_.begin(), armors_.end(),
            [](const TrackedArmor& armor) { return armor.referenceFormId && armor.manual && armor.admitted; });
        if (lastFrame_ != context.frameIndex || !anyDriven) {
            return;
        }
        api::collision::Environment physics{};
        if (collisionApi_->getEnvironment(client_.owner(), &physics) != api::Status::Ok || !isCurrent(physics.sample, context)) {
            return;
        }

        for (std::size_t i = 0; i < armors_.size(); ++i) {
            auto& armor = armors_[i];
            if (!armor.referenceFormId || !armor.manual || !armor.admitted) {
                continue;
            }
            if (!nativeAllowsInteraction(armor, context)) {
                forget(armor.referenceFormId);
                armor.manual = false;
                armor.collision.reset();
                clearHandsOn(i);
                continue;
            }

            const auto started = std::chrono::steady_clock::now();
            FrameScene scene{ armor.referenceFormId, armor.wheel, FrameScene::Purpose::WritePose };
            const auto fault = scene.resolveGuarded();
            if (fault || !scene.valid() || scene.rootIdentity() != armor.rootIdentity) {
                if (context.frameIndex >= nextFailureLogFrame_) {
                    logger::warn("Power armor source binding rejected ref={:08X} stage={} {} fault={:08X}",
                        armor.referenceFormId, scene.failure(), scene.failureDetail(), fault.value_or(0));
                    nextFailureLogFrame_ = context.frameIndex + kFailureLogIntervalFrames;
                }
                clearHandsOn(i);
                armor.manual = false;
                armor.collision.reset();
                continue;
            }
            if (const auto writeFault = scene.writePoseGuarded()) {
                logger::error("Power armor pose write failed ref={:08X} fault={:08X}", armor.referenceFormId, *writeFault);
                armor.manual = false;
                armor.collision.reset();
                clearHandsOn(i);
                continue;
            }

            // Fully closed again: give the frame back to the engine.
            if (armor.wheel.phase() == pa::Phase::Closed) {
                armor.collision.reset();
                forget(armor.referenceFormId);
                armor.manual = false;
                armor.wheel = {};
                logger::info("Power armor closed ref={:08X}; native collision restored, no activation/equip", armor.referenceFormId);
                continue;
            }

            // Only the wheel moves while it is turned; from opening on, the collision follows.
            if (armor.wheel.phase() != pa::Phase::Turning) {
                std::array<Frame, PowerArmorCollision::kChildShapes> drivers{};
                bool driversRead = true;
                for (std::size_t b = 0; b < drivers.size(); ++b) {
                    const auto driver = transforms::read(scene.collisionDrivers()[b]->world);
                    if (!driver) {
                        driversRead = false;
                        break;
                    }
                    drivers[b] = *driver;
                }
                const auto rootWorld = transforms::read(scene.root()->world);
                auto* reference = RE::TESForm::GetFormByID<RE::TESObjectREFR>(armor.referenceFormId);
                if (!armor.collision) {
                    armor.collision = std::make_unique<PowerArmorCollision>();
                }
                if (!driversRead || !rootWorld ||
                    !armor.collision->update(reference, scene.collisionOwner(), *rootWorld, drivers, physics.gameToHavokScale)) {
                    logger::error("Power armor collision update rejected ref={:08X}; authored ownership released", armor.referenceFormId);
                    armor.collision.reset();
                    armor.manual = false;
                    forget(armor.referenceFormId);
                    continue;
                }
            }

            const auto micros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
            armor.poseMicros += micros;
            armor.peakPoseMicros = (std::max)(armor.peakPoseMicros, micros);
            if (++armor.poseSamples == kPoseCostSamples) {
                logger::info("Power armor pose cost ref={:08X} nodes={} bones={} phase={} meanUs={:.1f} peakUs={:.1f}",
                    armor.referenceFormId, scene.nodeCount(), profile.bones.size(), static_cast<unsigned>(armor.wheel.phase()),
                    armor.poseMicros / armor.poseSamples, armor.peakPoseMicros);
                armor.poseSamples = 0;
                armor.poseMicros = 0;
                armor.peakPoseMicros = 0;
            }

            for (int h = 0; h < 2; ++h) {
                if (hands_[h].armor == static_cast<int>(i) && !presentHand(h, scene, context)) {
                    clearHand(h);
                }
            }
        }
    }

    // ---------------------------------------------------------------------------------------
    // Discovery
    // ---------------------------------------------------------------------------------------

    // Spreads the search over frames: a few saved open frames and a slice of the cell's
    // references every frame, then a pause after each full pass.
    void PowerArmorRuntime::scan()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        if (!cell) {
            return;
        }
        if (cellFormId_ != cell->GetFormID()) {
            clear(true);
            cellFormId_ = cell->GetFormID();
        }

        // Persistent references may live outside cell->references. Check only the bounded
        // list of saved open frames, never the game's global form map.
        for (int i = 0; i < kRememberedChecksPerFrame; ++i) {
            consider(opened_[rememberedCursor_].load());
            rememberedCursor_ = (rememberedCursor_ + 1) % opened_.size();
        }

        if (scanDelaySeconds_ > 0) {
            return;
        }
        const auto count = cell->references.size();
        for (int budget = 0; budget < kCellReferencesPerFrame && scanCursor_ < count; ++budget, ++scanCursor_) {
            auto* reference = cell->references[static_cast<std::uint32_t>(scanCursor_)].get();
            if (reference) {
                consider(reference->GetFormID());
            }
        }
        if (scanCursor_ >= count) {
            scanCursor_ = 0;
            scanDelaySeconds_ = kRescanDelaySeconds;
        }
    }

    // Starts tracking a reference when it is a profiled power armor frame near the player.
    void PowerArmorRuntime::consider(std::uint32_t referenceFormId)
    {
        const auto alreadyTracked = std::any_of(armors_.begin(), armors_.end(),
            [referenceFormId](const TrackedArmor& armor) { return armor.referenceFormId == referenceFormId; });
        if (!referenceFormId || alreadyTracked) {
            return;
        }
        auto* reference = RE::TESForm::GetFormByID<RE::TESObjectREFR>(referenceFormId);
        if (!FrameScene::isProfiledFrame(reference) || !reference->Get3D()) {
            return;
        }
        const auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return;
        }
        const auto offset = reference->GetPosition() - player->GetPosition();
        if (offset.x * offset.x + offset.y * offset.y + offset.z * offset.z > kDiscoveryRadius * kDiscoveryRadius) {
            return;
        }
        const auto slot = std::find_if(armors_.begin(), armors_.end(),
            [](const TrackedArmor& armor) { return !armor.referenceFormId; });
        if (slot == armors_.end()) {
            return;
        }
        *slot = {};
        slot->referenceFormId = referenceFormId;
        logger::info("Power armor frame discovered ref={:08X}", referenceFormId);
    }

    // Asks ROCK whether the game itself is using or blocking the frame. The frame must be
    // furniture whose activation ROCK can see, not blocked, not occupied or reserved, and of a
    // base form ROCK classifies as a power armor frame.
    bool PowerArmorRuntime::nativeAllowsInteraction(TrackedArmor& armor, const Context& context)
    {
        using api::grab::TargetDetailFlag;
        api::grab::ReferenceQuery query{};
        query.referenceFormId = armor.referenceFormId;
        stampGenerations(query, context);

        api::grab::ReferenceInteraction state{};
        if (grabApi_->queryReferenceInteraction(client_.owner(), &query, &state) != api::Status::Ok) {
            return false;
        }
        const auto required = bits(TargetDetailFlag::FurnitureUse, TargetDetailFlag::ActivationBlocked);
        if (state.referenceFormId != armor.referenceFormId || (state.flags & required) != required || state.activationBlocked ||
            state.furnitureInUse || state.furnitureInUseIncludingReservations) {
            return false;
        }

        // The full power armor query walks both armor hand bones; the result is a property of
        // the base form, so it is asked once per base form. Occupancy above stays fresh.
        if (!armor.classifiedBaseFormId || armor.classifiedBaseFormId != state.baseFormId) {
            api::grab::PowerArmorTarget result{};
            if (grabApi_->queryPowerArmorTarget(client_.owner(), &query, &result) != api::Status::Ok ||
                !(result.flags & bits(TargetDetailFlag::PowerArmorFrame)) ||
                result.frameReference.referenceFormId != armor.referenceFormId) {
                return false;
            }
            armor.classifiedBaseFormId = state.baseFormId;
        }
        return true;
    }

    // ---------------------------------------------------------------------------------------
    // ROCK leases for one hand
    // ---------------------------------------------------------------------------------------

    // Touch lease: shows ROCK's marker at the point (Indicator), keeps ROCK from starting its
    // own grab with this hand (ReserveGrab), and while the hand holds the mechanism (Attached)
    // also blocks the controller's game input and held-weapon trigger equip.
    bool PowerArmorRuntime::leaseTouch(
        int h, const TrackedArmor& armor, Vec3 point, bool attached, const Context& context, bool reserveGrab)
    {
        using Flag = api::touch::AuthoredFlag;
        auto& hand = hands_[h];

        api::touch::AuthoredHand request{};
        request.hand = kHandSide[h];
        request.referenceFormId = armor.referenceFormId;
        request.contactWorldGame = { static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z) };
        request.flags = attached    ? bits(Flag::ReserveGrab, Flag::Attached) :
                        reserveGrab ? bits(Flag::Indicator, Flag::ReserveGrab) :
                                      bits(Flag::Indicator);
        request.leaseFrames = kLeaseFrames;
        if (touchApi_->getSample(client_.owner(), &request.sample) != api::Status::Ok ||
            touchApi_->setAuthoredHand(client_.owner(), &request) != api::Status::Ok) {
            return false;
        }
        hand.touchLeased = true;

        if (attached) {
            using SuppressionFlag = api::input::HandInputSuppressionFlag;
            api::input::HandInputSuppressionRequest input{};
            input.hand = kHandSide[h];
            input.leaseFrames = kLeaseFrames;
            input.flags = bits(SuppressionFlag::SuppressOpenVrGameInput, SuppressionFlag::SuppressHeldWeaponTriggerEquip);
            stampGenerations(input, context);
            if (inputApi_->setHandInputSuppression(client_.owner(), &input) != api::Status::Ok) {
                return false;
            }
            hand.inputLeased = true;
        }
        return true;
    }

    // Hand-visual lease: draws the hand on the wheel rim with the authored grip.
    bool PowerArmorRuntime::presentHand(int h, const FrameScene& scene, const Context& context)
    {
        using Flag = api::animation::HandVisualAuthorityFlag;
        auto& hand = hands_[h];
        const bool left = h != 0;

        api::animation::HandVisualAuthorityRequest request{};
        request.hand = kHandSide[h];
        request.flags = bits(Flag::WorldTransform, Flag::FingerLocalTransforms);
        request.priority = kHandVisualPriority;
        request.fingerLocalTransformMask = kAllFingerJoints;
        request.worldTransform = transforms::toRock(pa::hand(profile, scene.liveWheel(), hand.contact, left, hand.tracked.scale));
        const auto grip = pa::grip(profile, left);
        for (std::size_t i = 0; i < grip.fingers.size(); ++i) {
            request.fingerLocalTransforms[i] = transforms::toRock(grip.fingers[i]);
        }
        request.leaseFrames = kLeaseFrames;
        stampGenerations(request, context);
        if (animationApi_->setHandVisualAuthority(client_.owner(), &request) != api::Status::Ok) {
            return false;
        }
        hand.visualLeased = true;
        return true;
    }

    void PowerArmorRuntime::clearHand(int h) noexcept
    {
        auto& hand = hands_[h];
        const auto side = kHandSide[h];
        if (hand.armor >= 0) {
            armors_[hand.armor].wheel.release(h);
        }
        if (hand.touchLeased) {
            (void)touchApi_->clearAuthoredHand(client_.owner(), side);
        }
        if (hand.visualLeased) {
            (void)animationApi_->clearHandVisualAuthority(client_.owner(), side);
        }
        if (hand.inputLeased) {
            (void)inputApi_->clearHandInputSuppression(client_.owner(), side);
        }
        hand.armor = -1;
        hand.touchLeased = false;
        hand.visualLeased = false;
        hand.inputLeased = false;
    }

    void PowerArmorRuntime::clearHandsOn(std::size_t armorIndex) noexcept
    {
        for (int h = 0; h < 2; ++h) {
            if (hands_[h].armor == static_cast<int>(armorIndex)) {
                clearHand(h);
            }
        }
    }

    // Lets go of everything. With restorePartial, a wheel left half-turned or a frame caught
    // mid-close is put back closed; open and opening frames keep their pose and are found
    // again from the saved list.
    void PowerArmorRuntime::clear(bool restorePartial) noexcept
    {
        clearHand(0);
        clearHand(1);
        if (restorePartial) {
            for (auto& armor : armors_) {
                const auto phase = armor.wheel.phase();
                const bool partial = phase == pa::Phase::Turning || phase == pa::Phase::Closing || phase == pa::Phase::Closed;
                if (!armor.referenceFormId || !armor.manual || !partial) {
                    continue;
                }
                FrameScene scene{ armor.referenceFormId, armor.wheel, FrameScene::Purpose::RestoreClosed };
                const auto fault = scene.resolveGuarded();
                if (!fault && scene.valid() && scene.rootIdentity() == armor.rootIdentity) {
                    (void)scene.writePoseGuarded();
                }
            }
        }
        armors_ = {};
        hands_ = {};
        cellFormId_ = 0;
        scanCursor_ = 0;
        rememberedCursor_ = 0;
        scanDelaySeconds_ = 0;
    }

    // ---------------------------------------------------------------------------------------
    // Open frames (co-save)
    // ---------------------------------------------------------------------------------------

    bool PowerArmorRuntime::isRemembered(std::uint32_t referenceFormId) const noexcept
    {
        return std::any_of(opened_.begin(), opened_.end(),
            [referenceFormId](const std::atomic<std::uint32_t>& id) { return id.load() == referenceFormId; });
    }

    bool PowerArmorRuntime::remember(std::uint32_t referenceFormId) noexcept
    {
        if (!referenceFormId) {
            return false;
        }
        if (isRemembered(referenceFormId)) {
            return true;
        }
        for (auto& id : opened_) {
            std::uint32_t empty = 0;
            if (id.compare_exchange_strong(empty, referenceFormId)) {
                return true;
            }
        }
        return false;
    }

    void PowerArmorRuntime::forget(std::uint32_t referenceFormId) noexcept
    {
        for (auto& id : opened_) {
            auto expected = referenceFormId;
            (void)id.compare_exchange_strong(expected, 0);
        }
    }

    void PowerArmorRuntime::save(const F4SE::SerializationInterface* serialization) noexcept
    {
        if (!serialization) {
            return;
        }
        auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            logger::error("Power armor open-state save failed: no data handler");
            return;
        }
        const SavedFormDirectory directory{ *handler };
        std::vector<saved_forms::SavedForm> frames;
        frames.reserve(opened_.size());
        for (const auto& id : opened_) {
            if (const auto value = id.load()) {
                if (auto frame = saved_forms::save(value, directory)) {
                    frames.push_back(std::move(*frame));
                } else {
                    logger::warn("Power armor frame {:08X} names no loaded plugin; not saved", value);
                }
            }
        }
        const auto write = [&](const void* data, const std::uint32_t bytes) { return serialization->WriteRecordData(data, bytes); };
        const auto count = static_cast<std::uint32_t>(frames.size());
        bool written = serialization->OpenRecord(kOpenedRecordType, kOpenedRecordVersion) && serialization->WriteRecordData(count);
        for (std::size_t i = 0; written && i < frames.size(); ++i) {
            written = saved_forms::write(frames[i], write);
        }
        if (!written) {
            logger::error("Power armor open-state save failed");
        } else {
            logger::info("Saved {} open power armor frames (version {})", count, kOpenedRecordVersion);
        }
    }

    bool PowerArmorRuntime::loadRecord(const F4SE::SerializationInterface* serialization, std::uint32_t type,
        std::uint32_t version, std::uint32_t length) noexcept
    {
        if (type != kOpenedRecordType) {
            return false;
        }
        if (version == kOpenedRecordVersion) {
            auto* handler = RE::TESDataHandler::GetSingleton();
            std::uint32_t remaining = length;
            std::uint32_t count = 0;
            if (!handler || remaining < sizeof(count) || serialization->ReadRecordData(count) != sizeof(count) ||
                count > opened_.size()) {
                logger::warn("Rejected malformed power armor state record version={} bytes={}", version, length);
                return true;
            }
            remaining -= sizeof(count);
            const SavedFormDirectory directory{ *handler };
            const auto read = [&](void* data, const std::uint32_t bytes) { return serialization->ReadRecordData(data, bytes); };
            std::uint32_t accepted = 0;
            std::uint32_t dropped = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto frame = saved_forms::read(read, remaining);
                if (!frame) {
                    logger::error("Power armor state record truncated after {} of {} frames", i, count);
                    break;
                }
                const auto resolved = saved_forms::resolve(*frame, directory);
                if (!resolved) {
                    if (dropped++ < kDroppedLogLines) {
                        logger::info("Power armor frame {} {:06X} dropped: {}", frame->file, frame->id,
                            saved_forms::statusName(resolved.status));
                    }
                    continue;
                }
                if (remember(resolved.formID)) {
                    ++accepted;
                }
            }
            logger::info("Loaded {} open power armor frames (version {}, {} dropped)", accepted, version, dropped);
            return true;
        }
        if (version != kOpenedRecordVersionRawIds || length % sizeof(std::uint32_t) || length > opened_.size() * sizeof(std::uint32_t)) {
            logger::warn("Rejected incompatible power armor state record version={} bytes={}", version, length);
            return false;
        }
        std::array<std::uint32_t, kMaxOpenedArmor> ids{};
        if (serialization->ReadRecordData(ids.data(), length) != length) {
            logger::error("Power armor state record truncated");
            return true;
        }
        std::uint32_t accepted = 0;
        for (std::uint32_t i = 0; i < length / sizeof(std::uint32_t); ++i) {
            // Form IDs of mods whose load order changed are remapped; missing ones are dropped.
            if (const auto id = serialization->ResolveFormID(ids[i]); id && *id && remember(*id)) {
                ++accepted;
            }
        }
        logger::info("Loaded {} open power armor frames", accepted);
        return true;
    }

    // ---------------------------------------------------------------------------------------
    // Diagnostics
    // ---------------------------------------------------------------------------------------

    void PowerArmorRuntime::logAdmission(
        const char* stage, const Context& context, api::Status status, std::uint32_t armorFlags) const
    {
        if (!diagnoseThisFrame_) {
            return;
        }
        const auto tracked = std::count_if(armors_.begin(), armors_.end(),
            [](const TrackedArmor& armor) { return armor.referenceFormId != 0; });
        logger::info("Power armor admission stage={} status={} context={:X} armor={:X} ready={} frame={} generations={}/{}/{} cell={:08X} cursor={} tracked={}",
            stage, static_cast<unsigned>(status), context.flags, armorFlags, dataReady_.load(), context.frameIndex,
            context.worldGeneration, context.skeletonGeneration, context.providerGeneration, cellFormId_, scanCursor_, tracked);
    }
}
