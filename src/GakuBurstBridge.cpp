#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <array>
#include <deque>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "GakuBurstBridge.h"
#include "GakuSwingPhysics.h"
#include "MinHook.h"
#include "Il2CppAccess.hpp"
#include "QuartzExperiment.hpp"
#include "QuartzProfile.hpp"
#include "SleeveMuscleProbe.hpp"
#include "SwingDiscovery.hpp"
#include "SwingSceneForceProfile.hpp"

namespace gbb {
static_assert(sizeof(void*) == 8, "Only measured Windows AMD64 is supported");
struct Handle { uint32_t version{}; int index{-1}, skeleton{-1}; };
static_assert(sizeof(Handle) == profile::HandleSize);
struct Pose { Handle handle; GbbQuaternion rotation{}; GbbVector3 position{}; int hid{-1}; };
struct Diagnostic {
    uint64_t sequence{}; void* actor{}; int frame{-1}; float time{}, dt{};
    GbbQuaternion before{}, target{}, after{}; uint32_t writes{}; bool injected{}, worldValid{};
    std::array<GbbWorldPose,2> worldBefore{}, worldTarget{}, worldAfter{};
};
struct SwingProbePose {
    Diagnostic head{};
    GbbQuaternion hipsBefore{}, hipsTarget{}, hipsAfter{};
    GbbVector3 hipsTargetPosition{};
    bool hipsBeforeValid{}, hipsAfterValid{};
};
struct SwingForceSample {
    uint64_t ticks{}, generation{};
    SwingProbePose pose{};
    std::array<float, profile::SwingSceneForceSize / sizeof(float)> raw{};
    bool valid{}, filtered{};
};
struct SwingForceCapture {
    static constexpr size_t Capacity = 512;
    uint64_t deadline{}, dropped{};
    size_t count{};
    std::array<SwingForceSample, Capacity> samples{};
};
struct DeltaTrace {
    uintptr_t caller{}, begin{}, end{};
    uint64_t calls{};
    float first{}, minimum{}, maximum{};
    DWORD firstThread{}, lastThread{};
};
inline uint64_t Ticks() { LARGE_INTEGER n{}; QueryPerformanceCounter(&n); return n.QuadPart; }
struct Timer {
    std::atomic<uint64_t> calls{}, total{}, last{}, maximum{};
    void Add(uint64_t ticks) noexcept {
        calls.fetch_add(1, std::memory_order_relaxed); total.fetch_add(ticks, std::memory_order_relaxed);
        last.store(ticks, std::memory_order_relaxed);
        auto old = maximum.load(std::memory_order_relaxed);
        while (old < ticks && !maximum.compare_exchange_weak(old, ticks, std::memory_order_relaxed)) {}
    }
};
bool ValidQuat(const GbbQuaternion& q) {
    float n = q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w;
    return std::isfinite(n) && n >= .5f && n <= 1.5f;
}
bool ValidVec(const GbbVector3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool ReadKey(void* raw, int offset, uintptr_t& key) {
    __try {
        if (!raw || offset < 0 || offset > 4096) return false;
        std::memcpy(&key, static_cast<char*>(raw) + offset, sizeof(key)); return key != 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ValidStream(void* stream) {
    __try {
        struct Stream { uint32_t version, padding; uintptr_t pointers[6]; } s;
        static_assert(sizeof(Stream) == profile::StreamSize);
        if (!stream) return false;
        std::memcpy(&s, stream, sizeof(s));
        return s.version >= 2 && s.pointers[0] && s.pointers[1] && s.pointers[2] && s.pointers[3] && s.pointers[5];
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool NotifyGuarded(GbbLogFn fn, void* context, int level, const char* message) {
    __try { fn(context, level, message); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
std::string JsonString(const char* value) {
    if (!value) return "null";
    std::string out{"\""};
    for (const auto* p = reinterpret_cast<const unsigned char*>(value); *p; ++p) {
        if (*p == '\"' || *p == '\\') { out += '\\'; out += static_cast<char>(*p); }
        else if (*p < 0x20) {
            char escaped[7]; std::snprintf(escaped, sizeof(escaped), "\\u%04x", *p); out += escaped;
        } else out += static_cast<char>(*p);
    }
    out += '\"'; return out;
}
void AppendFloat(std::string& json, float value) {
    if (!std::isfinite(value)) { json += "null"; return; }
    char buffer[32];
    std::snprintf(buffer,sizeof(buffer),"%.9g",value);
    json += buffer;
}
template<size_t N>
void AppendFloats(std::string& json, const std::array<float,N>& values) {
    json += '[';
    for (size_t i=0;i<N;++i) {
        if (i) json += ',';
        AppendFloat(json,values[i]);
    }
    json += ']';
}
void AppendQuaternion(std::string& json, const GbbQuaternion& q) {
    AppendFloats(json,std::array{q.x,q.y,q.z,q.w});
}
bool ReadSwingSceneForces(const void* output, SwingForceSample& sample) {
    if (!output) return false;
    __try {
        std::memcpy(sample.raw.data(), static_cast<const unsigned char*>(output)+profile::SwingSceneForceOffset,
                    profile::SwingSceneForceSize);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
} // namespace gbb
namespace gbb {
inline constexpr size_t kMaxHipsAncestors = 8;
struct AncestorBinding {
    void* transform{};
    Handle handle{};
    bool handleValid{}, isActorRoot{}, sceneValid{};
    GbbVector3 sceneLocalPos{};
    GbbQuaternion sceneLocalRot{};
};

struct Snapshot {
    void* actor{}; void* animator{}; void* rig{};
    uintptr_t hair{}, arm{}; uint64_t generation{}, ticks{};
    float time{}; int frame{-1}; bool inject{}, worldValid{}, beforeQuartz{}, sleeveDiagnostics{}, noSceneForces{}; uint32_t count{};
    std::array<Pose, GBB_MAX_BONES> poses{};
    std::array<void*, GBB_MAX_BONES> transforms{};
    std::array<GbbWorldPose, 2> anchors{};
    uint8_t ancestorCount{};
    uint8_t intermediateAncestorCount{};
    std::array<AncestorBinding, kMaxHipsAncestors> ancestors{};
};

class Bridge {
#if defined(GBB_TESTING)
    friend struct BridgeTestAccess;
#endif
    using SwingFn = void(*)(void*, void*);
    using PropertyReaderFn = void*(*)(const void*, void*, void*);
    struct ForceFilterScope { Bridge* actor; uint64_t generation; const SwingProbePose* pose; };
    static thread_local ForceFilterScope forceFilterScope_;
    struct SwingInvokeFrame {
        ForceFilterScope previousScope{};
        bool hasProbePose{};
        SwingProbePose probePose{};
        Bridge* matchedTarget{};
        uint64_t startTicks{};
    };
    struct SwingInvokeStack {
        static constexpr size_t InlineCapacity = 8;
        std::array<SwingInvokeFrame, InlineCapacity> frames{};
        size_t depth{};
        size_t overflowDepth{};
    };
    static thread_local SwingInvokeStack swingInvokeStack_;
    using DeltaFn = float(*)(void*);
    using BindFn = void(*)(void*, void*, Handle*, const void*);
    using ResolveFn = void(*)(Handle*, void*);
    using QuatFn = void(*)(Handle*, void*, GbbQuaternion*);
    using PosFn = void(*)(Handle*, void*, GbbVector3*);
    using GetRigFn = void*(*)(void*, void*, const void*);
    using PtrFn = void*(*)(void*);
    using ScenePosFn = GbbVector3(*)(void*);
    using SceneQuatFn = GbbQuaternion(*)(void*);
    Il2CppAccess meta_;
    profile::JobLayout jobLayout_{};
    bool discoveredLayoutVerified_{};
    void* rigType_{}; void* jobClass_{};
    const MethodInfo* bindInfo_{}; const MethodInfo* getRigInfo_{};
    BindFn bind_{}; GetRigFn getRig_{}; ResolveFn resolve_{};
    QuatFn readRotation_{}, writeRotation_{}, readWorldRotation_{}, writeWorldRotation_{};
    PosFn writePosition_{}, readWorldPosition_{}, writeWorldPosition_{};
    bool swingHipsHandleVerified_{};
    PtrFn getComponentTransform_{}, getTransformParent_{};
    ScenePosFn getSceneLocalPos_{};
    SceneQuatFn getSceneLocalRot_{};
    DeltaFn originalDelta_{}; SwingFn originalSwing_{};
    PropertyReaderFn originalPropertyReader_{};
    uintptr_t propertyReaderReturn_{};
    std::atomic<const char*> sceneForceStatus_{"scene_force_filter_uninitialized"};
    uint64_t filteredForceGeneration_{}; // Protected by mutex_.
    std::unique_ptr<SwingForceCapture> swingForceCapture_; // Protected by mutex_.
    std::atomic<bool> swingForceCaptureRequested_{};
    bool swingForceCaptureOpen_{}; // Root, main-thread-only DumpTraces state.
    void* deltaTarget_{}; void* swingTarget_{};
    bool hasSwingPhysicsService_{};
    GakuSwingPhysicsServiceV1 swingPhysicsService_{};
    bool usingSwingPhysicsService_{};
    uint64_t swingPhysicsRegistrationId_{};
    void* swingPhysicsTarget_{};
    SwingFn originalQuartz_{};
    void* quartzTarget_{};
    const profile::QuartzVariant* quartzVariant_{};
    std::atomic<bool> experimentReady_{};
    bool quartzAutoAttempted_{};
    std::atomic<uint64_t> quartzPasses_{}, quartzInjected_{}, pairedPasses_{};
    std::atomic<uint64_t> experimentGeneration_{}, experimentStarted_{}, pairedGeneration_{}, warmupSkips_{};
    Timer quartzNativeTimer_;
    std::array<std::atomic<uint64_t>, static_cast<unsigned>(experiment::Reject::Count)> pairRejects_{};
    static thread_local experiment::Pair<Snapshot> pair_;
    static thread_local experiment::WarmState warm_;
    static thread_local std::deque<experiment::Pair<Snapshot>> contextPairs_;
    static thread_local std::deque<experiment::WarmState> contextWarm_;
    SleeveMuscleProbe sleeveProbe_;
    HMODULE burst_{};
    uint32_t burstSize_{};
    profile::CleanModuleCode cleanBurstCode_{};
    profile::SwingCandidates swingCandidates_{};
    std::atomic<bool> discoveryArmed_{};
    std::atomic<uintptr_t> actualCaller_{};
    std::atomic<uint32_t> discoveredSwingEntry_{};
    std::atomic<const char*> activeProfile_{profile::Name};
    std::atomic<bool> observing_{true}, fault_{false}, stopped_{false};
    std::atomic<uint64_t> generation_{1};
    std::atomic<DWORD> mainThread_{};
    bool initialized_{}, failedInitialization_{}, deltaEnabled_{}, metadataLoaded_{};
    uint64_t discoveryStarted_{};
    std::atomic<uint64_t> frequency_{};
    std::mutex mutex_;
    Snapshot current_{}; Diagnostic diagnostic_{};
    std::array<DeltaTrace,32> traces_{};
    std::atomic<uint64_t> droppedTraces_{};
    uint32_t state_{GBB_STATE_UNINITIALIZED}; int result_{GBB_PENDING};
    char detail_[192]{"Waiting for first main-thread publish"};
    char initializationFailure_[192]{"Native initialization rejected"};
    // The callback pair is protected by mutex_. A host must keep an already
    // borrowed callback's code/context alive while it can still execute;
    // shutdown cancels future callbacks, not a callback already in flight.
    GbbLogFn log_{}; void* logContext_{};
    std::atomic<uint64_t> matches_{}, failures_{}, swingCalls_{}, expired_{}, identitySkips_{}, probeCalls_{};
    Timer publishTimer_, nativeTimer_, solverTimer_;
    static Bridge* self_;
    Bridge* owner_{};
    int contextSlot_{-1};
    void* contextActor_{};
    struct ContextSlot { GbbContext token{}; std::unique_ptr<Bridge> runtime; };
    std::deque<ContextSlot> contexts_{};
    uint64_t nextContext_{1};

    experiment::Pair<Snapshot>& PairState()
    {
        if (contextSlot_ < 0) return pair_;
        if (contextPairs_.size() <= static_cast<size_t>(contextSlot_))
            contextPairs_.resize(static_cast<size_t>(contextSlot_) + 1);
        return contextPairs_[static_cast<size_t>(contextSlot_)];
    }
    experiment::WarmState& WarmState()
    {
        if (contextSlot_ < 0) return warm_;
        if (contextWarm_.size() <= static_cast<size_t>(contextSlot_))
            contextWarm_.resize(static_cast<size_t>(contextSlot_) + 1);
        return contextWarm_[static_cast<size_t>(contextSlot_)];
    }
    SleeveMuscleProbe& SleeveProbe() { return owner_ ? owner_->sleeveProbe_ : sleeveProbe_; }
    bool Observing() const {
        return observing_.load(std::memory_order_acquire) && !stopped_.load(std::memory_order_acquire) &&
            (!owner_ || (owner_->observing_.load(std::memory_order_acquire) && !owner_->stopped_.load(std::memory_order_acquire)));
    }
    void CallbackFault(uint64_t admittedGeneration) noexcept {
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopped_.load(std::memory_order_acquire) ||
                (admittedGeneration && generation_.load(std::memory_order_acquire)!=admittedGeneration)) return;
            fault_.store(true,std::memory_order_release); PairState().Reset();
        } catch (...) {}
    }
    void CopyRuntime(const Bridge& source) {
        // Main-thread-only; worker callbacks are installed once by the owner.
        meta_=source.meta_; rigType_=source.rigType_; jobClass_=source.jobClass_; jobLayout_=source.jobLayout_;
        bindInfo_=source.bindInfo_; getRigInfo_=source.getRigInfo_; bind_=source.bind_; getRig_=source.getRig_;
        resolve_=source.resolve_; readRotation_=source.readRotation_; writeRotation_=source.writeRotation_;
        readWorldRotation_=source.readWorldRotation_; writeWorldRotation_=source.writeWorldRotation_;
        writePosition_=source.writePosition_; readWorldPosition_=source.readWorldPosition_;
        writeWorldPosition_=source.writeWorldPosition_;
        swingHipsHandleVerified_=source.swingHipsHandleVerified_;
        getComponentTransform_=source.getComponentTransform_; getTransformParent_=source.getTransformParent_;
        getSceneLocalPos_=source.getSceneLocalPos_; getSceneLocalRot_=source.getSceneLocalRot_;
        originalDelta_=source.originalDelta_; burst_=source.burst_; burstSize_=source.burstSize_;
        discoveryStarted_=source.discoveryStarted_;
        frequency_=source.frequency_.load(); mainThread_=source.mainThread_.load();
        quartzVariant_=source.quartzVariant_; experimentReady_=source.experimentReady_.load();
        metadataLoaded_=source.metadataLoaded_;
    }
    Bridge* Context(GbbContext token) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& slot:contexts_) if (token && slot.token==token) return slot.runtime.get();
        return nullptr;
    }
    Bridge* RouteJob(void* job,uint64_t* admittedGeneration=nullptr) {
        if (admittedGeneration) *admittedGeneration=0;
        if (!Observing()) return nullptr;
        uintptr_t hair{},arm{};
        if (!ReadJobIdentity(job, hair, arm)) return nullptr;
        std::lock_guard<std::mutex> lock(mutex_);
        Bridge* match{};
        auto consider=[&](Bridge* runtime,const Snapshot& source) {
            if (!runtime->Observing() || !source.count || source.hair!=hair || source.arm!=arm) return true;
            if (match) return false;
            match=runtime;
            if (admittedGeneration) *admittedGeneration=source.generation;
            return true;
        };
        if (!consider(this,current_)) return nullptr;
        for (auto& slot:contexts_) if (slot.token) {
            std::lock_guard<std::mutex> contextLock(slot.runtime->mutex_);
            if (!consider(slot.runtime.get(),slot.runtime->current_)) {
                identitySkips_.fetch_add(1,std::memory_order_relaxed); return nullptr;
            }
        }
        return match;
    }
    bool ReadJobIdentity(void* job, uintptr_t& hair, uintptr_t& arm) const {
        return ReadKey(job, jobLayout_.hair, hair) && ReadKey(job, jobLayout_.arm, arm);
    }
    bool UniqueSnapshot(const Snapshot& next) {
        Bridge* root=owner_ ? owner_ : this;
        std::lock_guard<std::mutex> lock(root->mutex_);
        auto aliases=[&](const Snapshot& old) { return old.count && old.hair==next.hair && old.arm==next.arm; };
        if (root!=this && aliases(root->current_)) return false;
        for (auto& slot:root->contexts_) if (slot.token && slot.runtime.get()!=this) {
            std::lock_guard<std::mutex> contextLock(slot.runtime->mutex_);
            if (aliases(slot.runtime->current_)) return false;
        }
        return true;
    }

    bool MainThread(bool claim) {
        DWORD actual = GetCurrentThreadId(), expected = mainThread_.load(std::memory_order_acquire);
        if (!expected && claim) {
            mainThread_.compare_exchange_strong(expected, actual, std::memory_order_acq_rel);
            expected = mainThread_.load(std::memory_order_acquire);
        }
        return !expected || actual == expected;
    }
    void Clock() {
        if (frequency_) return;
        LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); frequency_ = f.QuadPart;
    }
    void State(uint32_t state, int result, const char* detail) {
        bool changed;
        GbbLogFn log{}; void* context{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopped_.load(std::memory_order_acquire)) return;
            changed = state_ != state || result_ != result || std::strcmp(detail_, detail);
            state_ = state; result_ = result;
            std::snprintf(detail_, sizeof(detail_), "%s", detail);
            log = log_; context = logContext_;
        }
        // Logging is main-thread-only and occurs outside the snapshot mutex.
        if (changed && log && !stopped_.load(std::memory_order_acquire)) {
            bool delivered{};
            try { delivered = NotifyGuarded(log, context, result < 0 ? 2 : 1, detail); }
            catch (...) {}
            if (!delivered) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (log_ == log && logContext_ == context) { log_ = nullptr; logContext_ = nullptr; }
            }
        }
    }
    void Cancel(bool resetFault) {
        std::lock_guard<std::mutex> lock(mutex_);
        generation_.fetch_add(1, std::memory_order_release);
        if (resetFault) fault_.store(false, std::memory_order_release);
        current_ = {}; diagnostic_ = {};
    }
    bool LoadMetadata() {
        auto unavailable = [&](const char* reason) {
            std::snprintf(initializationFailure_, sizeof(initializationFailure_), "%s", reason); return false;
        };
        metadataLoaded_ = meta_.Load();
        if (!metadataLoaded_) return unavailable("Required GameAssembly IL2CPP exports unavailable");
        auto* stream = meta_.Class("UnityEngine.AnimationModule.dll", "UnityEngine.Animations", "AnimationStream");
        auto* handle = meta_.Class("UnityEngine.AnimationModule.dll", "UnityEngine.Animations", "TransformStreamHandle");
        auto* extensions = meta_.Class("UnityEngine.AnimationModule.dll", "UnityEngine.Animations", "AnimatorJobExtensions");
        auto* rig = meta_.Class("campus-submodule.Runtime.dll", "ActorAnimation", "CampusActorAnimationRig");
        auto* swing = meta_.Class("ActorAnimation.Runtime.dll", "ActorAnimation", "ActorAnimationSwingJobSkeleton");
        auto* component = meta_.Class("UnityEngine.CoreModule.dll", "UnityEngine", "Component");
        jobClass_ = meta_.Class("campus-submodule.Runtime.dll", "ActorAnimation", "CampusActorAnimationJob");
        if (!stream || !handle || !extensions || !rig || !swing || !jobClass_ || !component)
            return unavailable("Required AnimationStream, handle, rig or job metadata class missing");
        uint32_t align{};
        if (meta_.valueSize(stream, &align) != profile::StreamSize ||
            meta_.valueSize(handle, &align) != profile::HandleSize)
            return unavailable("AnimationStream or TransformStreamHandle value size changed");
        for (const auto& field : profile::StreamFields) if (!meta_.Offset(stream, field.name, field.offset)) {
            std::snprintf(initializationFailure_, sizeof(initializationFailure_), "AnimationStream field rejected: %s", field.name); return false;
        }
        for (const auto& field : profile::HandleFields) if (!meta_.Offset(handle, field.name, field.offset)) {
            std::snprintf(initializationFailure_, sizeof(initializationFailure_), "TransformStreamHandle field rejected: %s", field.name); return false;
        }
        discoveredLayoutVerified_ = meta_.JobLayout(jobClass_, swing, jobLayout_);
        if (!discoveredLayoutVerified_) {
            bool matched = false;
            for (const auto& candidate : profile::MeasuredProfiles) {
                if (meta_.Offset(jobClass_, "_quartzDriverHairJobBones", candidate.layout.hair, 0x15) &&
                    meta_.Offset(jobClass_, "_quartzDriverHumanoidArmJobBones", candidate.layout.arm, 0x15) &&
                    meta_.Offset(jobClass_, "_swingJobSkeleton", candidate.layout.swing, 0x11) &&
                    meta_.Offset(swing, "_time", candidate.layout.time, 0x0c)) {
                    jobLayout_ = candidate.layout;
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return unavailable("Campus job identity, Swing subobject or Swing clock layout unverified");
        }
        const char* layoutProfile{};
        if (profile::MatchesMeasuredLayout(jobLayout_, &layoutProfile))
            activeProfile_.store(layoutProfile, std::memory_order_release);
        void* readOnlyHandle = meta_.Class("Unity.Animation.Rigging.dll", "UnityEngine.Animations.Rigging", "ReadOnlyTransformHandle");
        swingHipsHandleVerified_ =
            meta_.ValueSize(readOnlyHandle) == 24 &&
            meta_.Offset(readOnlyHandle, "m_StreamHandle", 0, 0x11) &&
            meta_.Offset(readOnlyHandle, "m_InStream", profile::ReadOnlyHandleIsStream, 0x05) &&
            meta_.Offset(swing, "<rootHandle>k__BackingField", profile::SwingRootHandle, 0x11) &&
            meta_.Offset(swing, "<hipsHandle>k__BackingField", profile::SwingHipsHandle, 0x11);
        rigType_ = meta_.typeObject(meta_.classType(rig));
        bindInfo_ = meta_.methodFind(extensions, "InternalBindStreamTransform", 3);
        getRigInfo_ = meta_.methodFind(component, "GetComponentInChildren", 1);
        bind_ = bindInfo_ ? reinterpret_cast<BindFn>(bindInfo_->pointer) : nullptr;
        getRig_ = getRigInfo_ ? reinterpret_cast<GetRigFn>(getRigInfo_->pointer) : nullptr;
        resolve_ = reinterpret_cast<ResolveFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::ResolveInternal"));
        readRotation_ = reinterpret_cast<QuatFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::GetLocalRotationInternal_Injected"));
        writeRotation_ = reinterpret_cast<QuatFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::SetLocalRotationInternal_Injected"));
        writePosition_ = reinterpret_cast<PosFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::SetLocalPositionInternal_Injected"));
        readWorldRotation_ = reinterpret_cast<QuatFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::GetRotationInternal_Injected"));
        readWorldPosition_ = reinterpret_cast<PosFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::GetPositionInternal_Injected"));
        writeWorldRotation_ = reinterpret_cast<QuatFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::SetRotationInternal_Injected"));
        writeWorldPosition_ = reinterpret_cast<PosFn>(meta_.icall("UnityEngine.Animations.TransformStreamHandle::SetPositionInternal_Injected"));
        deltaTarget_ = meta_.icall("UnityEngine.Animations.AnimationStream::GetDeltaTime");
        const void* required[] = {reinterpret_cast<void*>(bind_), reinterpret_cast<void*>(getRig_),
            reinterpret_cast<void*>(resolve_), reinterpret_cast<void*>(readRotation_),
            reinterpret_cast<void*>(writeRotation_), reinterpret_cast<void*>(writePosition_), deltaTarget_};
        for (auto* fn : required) if (!profile::Executable(fn)) return unavailable("Required bind, component method or native stream icall unavailable");
        if (!profile::Executable(reinterpret_cast<void*>(readWorldRotation_))) readWorldRotation_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(readWorldPosition_))) readWorldPosition_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(writeWorldRotation_))) writeWorldRotation_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(writeWorldPosition_))) writeWorldPosition_ = nullptr;

        if (const auto* compTransformInfo = meta_.methodFind(component, "get_transform", 0))
            getComponentTransform_ = reinterpret_cast<PtrFn>(compTransformInfo->pointer);
        if (void* transformClass = meta_.Class("UnityEngine.CoreModule.dll", "UnityEngine", "Transform")) {
            if (const auto* parentInfo = meta_.methodFind(transformClass, "get_parent", 0))
                getTransformParent_ = reinterpret_cast<PtrFn>(parentInfo->pointer);
            if (const auto* lpInfo = meta_.methodFind(transformClass, "get_localPosition", 0))
                getSceneLocalPos_ = reinterpret_cast<ScenePosFn>(lpInfo->pointer);
            if (const auto* lrInfo = meta_.methodFind(transformClass, "get_localRotation", 0))
                getSceneLocalRot_ = reinterpret_cast<SceneQuatFn>(lrInfo->pointer);
        }
        if (!profile::Executable(reinterpret_cast<void*>(getComponentTransform_))) getComponentTransform_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(getTransformParent_))) getTransformParent_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(getSceneLocalPos_))) getSceneLocalPos_ = nullptr;
        if (!profile::Executable(reinterpret_cast<void*>(getSceneLocalRot_))) getSceneLocalRot_ = nullptr;
        return rigType_ != nullptr || unavailable("Rig managed System.Type unavailable");
    }
    bool Initialize() {
        if (owner_) {
            if (owner_->failedInitialization_ || (!owner_->initialized_ && !owner_->Initialize())) {
                owner_->failedInitialization_=true;
                std::snprintf(initializationFailure_,sizeof(initializationFailure_),"%s",owner_->initializationFailure_);
                return false;
            }
            CopyRuntime(*owner_); initialized_=true; return true;
        }
        Clock();
        if (!frequency_ || !LoadMetadata()) return false;
        burst_ = GetModuleHandleW(L"lib_burst_generated.dll");
        burstSize_ = profile::ImageSize(burst_);
        if (!burstSize_) { std::snprintf(initializationFailure_, sizeof(initializationFailure_), "lib_burst_generated.dll not loaded or PE image invalid"); return false; }
        cleanBurstCode_.Load(burst_);
        if (discoveredLayoutVerified_) swingCandidates_ = profile::ScanSwing(burst_, jobLayout_.swing, jobLayout_.time, &cleanBurstCode_);
        std::snprintf(initializationFailure_, sizeof(initializationFailure_), "MinHook initialization, module pin or Delta hook failed");
        const auto status = MH_Initialize();
        if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) return false;
        // Keep trampolines and this module alive even if the optional client
        // unloads. Shutdown leaves hooks inert and does not reclaim worker code.
        HMODULE pinned{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&DeltaDetour), &pinned)) return false;
        if (MH_CreateHook(deltaTarget_, reinterpret_cast<void*>(&DeltaDetour), reinterpret_cast<void**>(&originalDelta_)) != MH_OK) return false;
        discoveryArmed_.store(true, std::memory_order_release);
        if (MH_EnableHook(deltaTarget_) != MH_OK) {
            discoveryArmed_.store(false, std::memory_order_release);
            MH_RemoveHook(deltaTarget_); originalDelta_ = nullptr; return false;
        }
        deltaEnabled_ = true; discoveryStarted_ = Ticks(); initialized_ = true;
        State(GBB_STATE_DISCOVERING, GBB_PENDING, "Metadata accepted; waiting for a verified live Swing caller");
        return true;
    }
    profile::SwingCandidate ObservedCandidate(uintptr_t caller) const {
        for (unsigned i = 0; i < swingCandidates_.count; ++i) {
            const auto& candidate = swingCandidates_.values[i];
            if (profile::ObservedDelta(burst_, candidate, caller, deltaTarget_)) return candidate;
        }
        return {};
    }
    static float DeltaDetour(void* stream) {
        auto* self = self_;
        const float result = self->originalDelta_(stream);
        if (self->Observing() && self->discoveryArmed_.load(std::memory_order_acquire)) {
            self->probeCalls_.fetch_add(1, std::memory_order_relaxed);
            const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
            CaptureTraceGuarded(self, caller, result);
            if (!self->actualCaller_.load(std::memory_order_relaxed) &&
                (profile::VerifyMeasuredCaller(caller, self->burst_, self->deltaTarget_, self->jobLayout_, nullptr, &self->cleanBurstCode_) ||
                 self->ObservedCandidate(caller).entry)) {
                uintptr_t zero{};
                self->actualCaller_.compare_exchange_strong(zero, caller, std::memory_order_release);
            }
        }
        return result;
    }
    void CaptureTrace(uintptr_t caller, float dt) {
        const auto base = reinterpret_cast<uintptr_t>(burst_);
        if (!burstSize_ || caller < base || caller - base >= burstSize_) return;
        DWORD64 image{};
        const auto* function = RtlLookupFunctionEntry(caller, &image, nullptr);
        const uintptr_t begin = function && image == base ? function->BeginAddress : 0;
        const uintptr_t end = function && image == base ? function->EndAddress : 0;
        const uintptr_t rva = caller - base;
        const DWORD thread = GetCurrentThreadId();
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_.load(std::memory_order_acquire)) return;
        for (auto& trace : traces_) {
            if (trace.calls && trace.caller != rva) continue;
            if (!trace.calls) {
                trace.caller = rva; trace.begin = begin; trace.end = end;
                trace.first = trace.minimum = trace.maximum = dt; trace.firstThread = thread;
            }
            ++trace.calls; trace.lastThread = thread;
            if (std::isfinite(dt)) {
                if (!std::isfinite(trace.minimum) || dt < trace.minimum) trace.minimum = dt;
                if (!std::isfinite(trace.maximum) || dt > trace.maximum) trace.maximum = dt;
            }
            return;
        }
        droppedTraces_.fetch_add(1, std::memory_order_relaxed);
    }
    static void CaptureTraceCpp(Bridge* self, uintptr_t caller, float dt) noexcept {
        try { self->CaptureTrace(caller, dt); }
        catch (...) { self->droppedTraces_.fetch_add(1, std::memory_order_relaxed); }
    }
    static void CaptureTraceGuarded(Bridge* self, uintptr_t caller, float dt) {
        __try { CaptureTraceCpp(self, caller, dt); }
        __except(EXCEPTION_EXECUTE_HANDLER) { self->droppedTraces_.fetch_add(1, std::memory_order_relaxed); }
    }
    void StopDiscovery() {
        discoveryArmed_.store(false, std::memory_order_release);
        // The retained trampoline can still read a valid stream in NativePass.
        if (deltaEnabled_ && MH_DisableHook(deltaTarget_) == MH_OK) deltaEnabled_ = false;
    }
    bool Discover() {
        if (owner_) {
            const bool discovered=owner_->Discover();
            if (discovered) swingTarget_=owner_->swingTarget_;
            else if (owner_->failedInitialization_) failedInitialization_ = true;
            return discovered;
        }
        if (swingTarget_) return true;
        if (failedInitialization_) return false;
        const auto caller = actualCaller_.load(std::memory_order_acquire);
        if (!caller) {
            if (Ticks() - discoveryStarted_ > frequency_ * 10) {
                failedInitialization_ = true;
                StopDiscovery();
            }
            return false;
        }
        auto fail = [this]() {
            failedInitialization_ = true;
            StopDiscovery();
            return false;
        };
        const char* matchedProfile{};
        auto verified = profile::VerifyMeasuredCaller(caller, burst_, deltaTarget_, jobLayout_, &matchedProfile, &cleanBurstCode_);
        profile::SwingCandidate candidate{};
        if (!verified) {
            candidate = ObservedCandidate(caller);
            if (!candidate.entry) return fail();
            verified = reinterpret_cast<uintptr_t>(burst_) + candidate.entry;
            if (!profile::Executable(reinterpret_cast<void*>(verified))) return fail();
        }
        auto* target = reinterpret_cast<void*>(verified);
        if (candidate.entry)
            discoveredSwingEntry_.store(candidate.entry, std::memory_order_release);
        bool hookedViaService = false;
        {
            bool useService = false;
            GakuSwingPhysicsServiceV1 service{};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                useService = hasSwingPhysicsService_ && !stopped_.load(std::memory_order_acquire);
                service = swingPhysicsService_;
            }
            if (useService) {
                uint64_t regId = 0;
                if (TryInstallSwingPhysicsInjector(service, this, target, regId)) {
                    bool shutDownMidInstall = false;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (stopped_.load(std::memory_order_acquire)) {
                            shutDownMidInstall = true;
                        } else {
                            usingSwingPhysicsService_ = true;
                            swingPhysicsTarget_ = target;
                            swingPhysicsRegistrationId_ = regId;
                            hookedViaService = true;
                        }
                    }
                    if (shutDownMidInstall) {
                        ShutdownSwingPhysicsServiceGuarded(service, regId, target);
                        return false;
                    }
                }
            }
        }
        if (!hookedViaService) {
            if (MH_CreateHook(target, reinterpret_cast<void*>(&SwingDetour), reinterpret_cast<void**>(&originalSwing_)) != MH_OK) {
                discoveredSwingEntry_.store(0, std::memory_order_release);
                return fail();
            }
            if (MH_EnableHook(target) != MH_OK) {
                MH_RemoveHook(target); originalSwing_ = nullptr;
                discoveredSwingEntry_.store(0, std::memory_order_release);
                return fail();
            }
        }
        swingTarget_ = target;
        if (matchedProfile) activeProfile_.store(matchedProfile, std::memory_order_release);
        else if (candidate.entry) activeProfile_.store(profile::DiscoveredName, std::memory_order_release);
        StopDiscovery();
        State(GBB_STATE_READY, GBB_OK,
              hookedViaService
                  ? "Verified native Swing Layer 1 injector ready; BeforeQuartz experiment OFF"
                  : "Verified native Swing hook ready; BeforeQuartz experiment OFF");
        return true;
    }
    static void* PropertyReaderDetour(const void* table, void* output, void* stream) {
        auto* self = self_;
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        void* result = self->originalPropertyReader_(table, output, stream);
        const auto scope = forceFilterScope_;
        if (result == output && caller == self->propertyReaderReturn_ && scope.actor)
            scope.actor->FilterSceneForces(output, scope.generation, scope.pose);
        return result;
    }
    void FilterSceneForces(void* output, uint64_t generation, const SwingProbePose* pose=nullptr) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!Observing() || fault_.load(std::memory_order_acquire) ||
            generation_.load(std::memory_order_acquire) != generation) return;
        SwingForceSample* sample{};
        if (pose && pose->head.injected && swingForceCapture_ && swingForceCapture_->deadline) {
            auto& capture = *swingForceCapture_;
            const auto ticks = Ticks();
            if (ticks > capture.deadline) {
                swingForceCaptureRequested_.store(false,std::memory_order_release);
            } else if (capture.count >= capture.samples.size()) {
                ++capture.dropped;
            } else {
                sample = &capture.samples[capture.count++];
                sample->ticks = ticks;
                sample->generation = generation;
                sample->pose = *pose;
                sample->valid = ReadSwingSceneForces(output,*sample);
            }
        }
        const bool filtered = profile::ClearSwingSceneForces(output);
        if (filtered) filteredForceGeneration_ = generation;
        if (sample) sample->filtered = filtered;
    }
    void InstallSceneForceFilter() {
        if (owner_) { owner_->InstallSceneForceFilter(); return; }
        if (stopped_.load(std::memory_order_acquire) || !swingTarget_ ||
            std::strcmp(sceneForceStatus_.load(std::memory_order_relaxed), "scene_force_filter_uninitialized")) return;
        const auto status = [this](const char* detail) { sceneForceStatus_.store(detail, std::memory_order_release); };
        if (discoveredSwingEntry_.load(std::memory_order_acquire)) { status("scene_force_reader_profile_unverified"); return; }
        const auto* variant = profile::VerifySwingPropertyReader(burst_, reinterpret_cast<uintptr_t>(swingTarget_));
        if (!variant) { status("scene_force_reader_profile_unverified"); return; }
        void* data = meta_.Class("ActorAnimation.Runtime.dll", "ActorAnimation", "ActorAnimationManagePropertyData");
        uint32_t align{};
        if (!data || meta_.valueSize(data, &align) != profile::SwingPropertiesSize ||
            !meta_.Offset(data, "globalForce", profile::SwingSceneForceOffset, 0x11) ||
            !meta_.Offset(data, "windDirection", 44, 0x11)) {
            status("scene_force_output_layout_unverified");
            return;
        }
        static constexpr const char* floats[]{
            "windPower", "windFluctuation", "windWaveAmplitude", "windWaveFrequency", "windWavePhase",
            "windRangeMax", "windRangeMin", "windRangeFrequency", "windRangePhase", "randomPower", "randomFluctuation"};
        for (unsigned i = 0; i < std::size(floats); ++i) {
            if (!meta_.Offset(data, floats[i], 56 + i * sizeof(float), 0x0c)) {
                status("scene_force_output_layout_unverified");
                return;
            }
        }
        const auto base = reinterpret_cast<uintptr_t>(burst_);
        void* reader = reinterpret_cast<void*>(base + variant->reader);
        propertyReaderReturn_ = base + variant->callReturn;
        if (MH_CreateHook(reader, reinterpret_cast<void*>(&PropertyReaderDetour),
                         reinterpret_cast<void**>(&originalPropertyReader_)) != MH_OK) {
            status("scene_force_reader_hook_create_failed");
            return;
        }
        if (MH_EnableHook(reader) != MH_OK) {
            MH_RemoveHook(reader);
            originalPropertyReader_ = nullptr;
            status("scene_force_reader_hook_enable_failed");
            return;
        }
        status("scene_force_filter_armed");
    }
    bool EnableQuartzExperiment() {
        if (experimentReady_.load(std::memory_order_acquire)) return true;
        if (owner_) {
            if (!owner_->EnableQuartzExperiment()) return false;
            quartzVariant_=owner_->quartzVariant_;
            experimentReady_.store(true,std::memory_order_release); return true;
        }
        // This optional gate cannot disable the proven Swing-only OFF path.
        if (discoveredSwingEntry_.load(std::memory_order_acquire)) return false;
        quartzVariant_ = profile::VerifyQuartz(burst_,reinterpret_cast<uintptr_t>(swingTarget_));
        if (!quartzVariant_) return false;
        if (!quartzTarget_) {
            quartzTarget_ = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(burst_) + quartzVariant_->quartz);
            if (MH_CreateHook(quartzTarget_,reinterpret_cast<void*>(&QuartzDetour),reinterpret_cast<void**>(&originalQuartz_)) != MH_OK) {
                quartzTarget_=nullptr; return false;
            }
        }
        if (MH_EnableHook(quartzTarget_) != MH_OK) return false;
        experimentReady_.store(true,std::memory_order_release);
        return true;
    }
    static bool BindGuarded(BindFn fn, void* animator, void* transform, Handle* handle, const void* info) {
        __try { fn(animator, transform, handle, info); return handle->version && handle->index >= 0; }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static void* CallPtrGuarded(PtrFn fn, void* obj) noexcept {
        __try { return (fn && obj) ? fn(obj) : nullptr; }
        __except(EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    static bool ReadSceneLocalTransformGuarded(ScenePosFn getLP, SceneQuatFn getLR,
                                                void* t, GbbVector3& lp, GbbQuaternion& lr) noexcept {
        __try {
            if (!t || !getLP || !getLR) return false;
            GbbVector3 l = getLP(t);
            GbbQuaternion r = getLR(t);
            if (!ValidVec(l) || !ValidQuat(r)) return false;
            lp = l; lr = r;
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    bool ReadRigIdentity(void* actor, void* expectedAnimator, Snapshot& next) {
        void* rig = getRig_(actor, rigType_, getRigInfo_);
        if (!rig) return false;
        void* klass = meta_.objectClass(rig);
        void* jf = meta_.Field(klass, "_job", 0x12), *af = meta_.Field(klass, "_animator", 0x12);
        if (!jf || !af) return false;
        void* boxed{}, *animator{};
        meta_.fieldRead(rig, jf, &boxed); meta_.fieldRead(rig, af, &animator);
        if (!boxed || animator != expectedAnimator || meta_.objectClass(boxed) != jobClass_) return false;
        next.actor = actor; next.animator = animator; next.rig = rig;
        return ReadJobIdentity(meta_.unbox(boxed), next.hair, next.arm);
    }
    bool BuildSnapshot(const GbbFrame& frame, Snapshot& next) {
        if (!ReadRigIdentity(frame.actor, frame.animator, next)) return false;
        void* animator = next.animator;
        Snapshot old;
        { std::lock_guard<std::mutex> lock(mutex_); old = current_; }
        const bool same = old.actor == next.actor && old.animator == next.animator && old.rig == next.rig &&
                          old.hair == next.hair && old.arm == next.arm;
        unsigned anchors{};
        void* hipsTransform{};
        for (uint32_t i = 0; i < frame.bone_count; ++i) {
            const auto& b = frame.bones[i]; auto& p = next.poses[i]; p.hid = b.humanoid_id;
            if (p.hid == 0) hipsTransform = b.transform;
            if (same && i < old.count && old.transforms[i] == b.transform && old.poses[i].hid == p.hid) p.handle = old.poses[i].handle;
            else if (!BindGuarded(bind_, animator, b.transform, &p.handle, bindInfo_)) return false;
            p.rotation = b.local_rotation; p.position = b.local_position; next.transforms[i] = b.transform;
            if ((frame.flags & GBB_FRAME_WORLD_DIAGNOSTICS) && (b.flags & GBB_BONE_WORLD_VALID) &&
                (p.hid == 10 || p.hid == 0) && ValidQuat(b.world_rotation) && ValidVec(b.world_position)) {
                const int index = p.hid == 10 ? 0 : 1;
                next.anchors[index] = {b.world_rotation, b.world_position}; anchors |= 1u << index;
            }
        }
        next.ancestorCount = 0;
        next.intermediateAncestorCount = 0;
        if (hipsTransform && getTransformParent_) {
            void* actorTransform = getComponentTransform_ ? CallPtrGuarded(getComponentTransform_, frame.actor) : nullptr;
            void* cur = CallPtrGuarded(getTransformParent_, hipsTransform);
            while (cur && next.ancestorCount < kMaxHipsAncestors) {
                const uint8_t k = next.ancestorCount;
                auto& anc = next.ancestors[k];
                anc.transform = cur;
                anc.isActorRoot = (actorTransform && cur == actorTransform);
                if (anc.isActorRoot) {
                    next.intermediateAncestorCount = k;
                    ++next.ancestorCount;
                    break;
                }
                if (same && k < old.ancestorCount && old.ancestors[k].transform == cur && old.ancestors[k].handleValid) {
                    anc.handle = old.ancestors[k].handle;
                    anc.handleValid = true;
                } else {
                    anc.handleValid = BindGuarded(bind_, animator, cur, &anc.handle, bindInfo_);
                }
                anc.sceneValid = ReadSceneLocalTransformGuarded(
                    getSceneLocalPos_, getSceneLocalRot_, cur, anc.sceneLocalPos, anc.sceneLocalRot);
                ++next.ancestorCount;
                cur = CallPtrGuarded(getTransformParent_, cur);
            }
        }
        next.count = frame.bone_count; next.worldValid = anchors == 3;
        next.time = frame.clip_time; next.frame = frame.unity_frame;
        next.inject = (frame.flags & GBB_FRAME_INJECT) != 0;
        next.noSceneForces = next.inject && (frame.flags & GBB_FRAME_NO_SCENE_FORCES) != 0;
        next.beforeQuartz = (frame.flags & GBB_FRAME_BEFORE_QUARTZ) != 0; next.ticks = Ticks();
        next.sleeveDiagnostics = (frame.flags & GBB_FRAME_SLEEVE_DIAGNOSTICS) != 0;
        return true;
    }
    bool ReadProbeRotation(Handle& handle, void* stream, GbbQuaternion& result) {
        __try { readRotation_(&handle,stream,&result); return ValidQuat(result); }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    void SyncSwingHipsReference(void* swing, const Snapshot& s, int hipsIdx, void* stream) noexcept {
        if (!swing || !swingHipsHandleVerified_ || !resolve_ || !readWorldPosition_ || !writeWorldPosition_ ||
            hipsIdx < 0 || static_cast<uint32_t>(hipsIdx) >= s.count) return;
        __try {
            const auto* base = static_cast<const unsigned char*>(swing);
            if (base[profile::SwingHipsHandle + profile::ReadOnlyHandleIsStream] != 1 ||
                base[profile::SwingRootHandle + profile::ReadOnlyHandleIsStream] != 1) return;
            Handle hipsRef{}, rootRef{};
            std::memcpy(&hipsRef, base + profile::SwingHipsHandle, sizeof(Handle));
            std::memcpy(&rootRef, base + profile::SwingRootHandle, sizeof(Handle));
            if (!hipsRef.version || hipsRef.index < 0 || !rootRef.version || rootRef.index < 0 ||
                hipsRef.index == rootRef.index) return;
            for (uint32_t i = 0; i < s.count; ++i)
                if (s.poses[i].handle.index == hipsRef.index) return;
            for (uint8_t k = 0; k < s.ancestorCount; ++k)
                if (s.ancestors[k].handleValid && s.ancestors[k].handle.index == hipsRef.index) return;
            resolve_(&rootRef, stream);
            if (rootRef.skeleton < 0) return;
            GbbVector3 rootWorldPos{};
            readWorldPosition_(&rootRef, stream, &rootWorldPos);
            if (!ValidVec(rootWorldPos)) return;
            GbbQuaternion rootWorldRot{};
            bool hasRootRot = false;
            if (readWorldRotation_ && writeWorldRotation_) {
                readWorldRotation_(&rootRef, stream, &rootWorldRot);
                hasRootRot = ValidQuat(rootWorldRot);
            }
            Handle hipHandle = s.poses[hipsIdx].handle;
            GbbVector3 hipsWorldPos{};
            readWorldPosition_(&hipHandle, stream, &hipsWorldPos);
            if (!ValidVec(hipsWorldPos)) return;
            resolve_(&hipsRef, stream);
            if (hipsRef.skeleton < 0) return;
            GbbVector3 targetPos{hipsWorldPos.x, rootWorldPos.y, hipsWorldPos.z};
            writeWorldPosition_(&hipsRef, stream, &targetPos);
            if (hasRootRot) writeWorldRotation_(&hipsRef, stream, &rootWorldRot);
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    bool NativePass(Snapshot& s, void* stream, Diagnostic& d, SwingProbePose* probe=nullptr, void* swing=nullptr) {
        __try {
            if (!Observing() || !ValidStream(stream) ||
                generation_.load(std::memory_order_acquire) != s.generation) return false;
            d.dt = originalDelta_(stream);
            int head = -1, hips = -1;
            // All resolutions must succeed before the first write.
            for (uint32_t i = 0; i < s.count; ++i) {
                auto& p = s.poses[i]; resolve_(&p.handle, stream);
                if (p.handle.skeleton < 0) return false;
                if (p.hid == 10) head = static_cast<int>(i);
                if (p.hid == 0) hips = static_cast<int>(i);
            }
            if (head < 0 || hips < 0) return false;
            auto& h = s.poses[head]; readRotation_(&h.handle, stream, &d.before); d.target = h.rotation;
            if (probe) {
                auto& hip = s.poses[hips];
                probe->hipsBeforeValid = ReadProbeRotation(hip.handle,stream,probe->hipsBefore);
                probe->hipsTarget = hip.rotation;
                probe->hipsTargetPosition = hip.position;
            }
            d.worldValid = s.worldValid && readWorldRotation_ && readWorldPosition_;
            d.worldTarget = s.anchors;
            if (d.worldValid) {
                const int indices[] = {head, hips};
                for (int n = 0; n < 2; ++n) {
                    auto* handle = &s.poses[indices[n]].handle;
                    readWorldRotation_(handle, stream, &d.worldBefore[n].rotation);
                    readWorldPosition_(handle, stream, &d.worldBefore[n].position);
                }
            }
            d.injected = s.inject && !fault_.load(std::memory_order_acquire);
            bool ancResolved[kMaxHipsAncestors]{};
            const uint8_t ancSyncCount = s.intermediateAncestorCount < kMaxHipsAncestors
                ? s.intermediateAncestorCount : static_cast<uint8_t>(kMaxHipsAncestors);
            if (d.injected) {
                for (uint8_t k = 0; k < ancSyncCount; ++k) {
                    auto& anc = s.ancestors[k];
                    if (!anc.handleValid || !anc.sceneValid || anc.isActorRoot) continue;
                    resolve_(&anc.handle, stream);
                    ancResolved[k] = anc.handle.skeleton >= 0;
                }
            }
            if (!Observing() ||
                generation_.load(std::memory_order_acquire) != s.generation) { d.injected = false; return false; }
            if (d.injected) {
                for (int k = static_cast<int>(ancSyncCount) - 1; k >= 0; --k) {
                    if (!ancResolved[k]) continue;
                    auto& anc = s.ancestors[k];
                    writeRotation_(&anc.handle, stream, &anc.sceneLocalRot);
                    writePosition_(&anc.handle, stream, &anc.sceneLocalPos);
                }
                for (uint32_t i = 0; i < s.count; ++i) {
                    auto& p = s.poses[i]; writeRotation_(&p.handle, stream, &p.rotation);
                    if (p.hid == 0) writePosition_(&p.handle, stream, &p.position);
                    ++d.writes;
                }
                if (swing) SyncSwingHipsReference(swing, s, hips, stream);
            }
            readRotation_(&h.handle, stream, &d.after);
            if (probe) probe->hipsAfterValid = ReadProbeRotation(s.poses[hips].handle,stream,probe->hipsAfter);
            if (d.worldValid) {
                const int indices[] = {head, hips};
                for (int n = 0; n < 2; ++n) {
                    auto* handle = &s.poses[indices[n]].handle;
                    readWorldRotation_(handle, stream, &d.worldAfter[n].rotation);
                    readWorldPosition_(handle, stream, &d.worldAfter[n].position);
                }
            }
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    void PairRejected(experiment::Reject reason, bool inject, uint64_t expectedGeneration) {
        PairState().Reset(); pairRejects_[static_cast<unsigned>(reason)].fetch_add(1,std::memory_order_relaxed);
        // A stalled main thread or a worker resuming without its old pair is
        // not a stream write fault. Forward this pass untouched and let the
        // next complete same-source pair recover, without clearing real faults.
        if (reason == experiment::Reject::Expired) expired_.fetch_add(1,std::memory_order_relaxed);
        if (reason == experiment::Reject::Expired || reason == experiment::Reject::Missing ||
            reason == experiment::Reject::Generation) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stopped_.load(std::memory_order_acquire) && generation_.load(std::memory_order_acquire)==expectedGeneration) {
            failures_.fetch_add(1,std::memory_order_relaxed);
            if (inject) fault_.store(true,std::memory_order_release);
        }
    }
    bool BeforeQuartz(void* job, void* stream, uintptr_t caller,uint64_t admittedGeneration=0) {
        const auto bridgeStart=Ticks();
        if (!experimentReady_.load(std::memory_order_acquire) || !Observing()) return false;
        Snapshot s; { std::lock_guard<std::mutex> lock(mutex_); s = current_; }
        if (admittedGeneration && s.generation!=admittedGeneration) return false;
        if (!s.count || !s.beforeQuartz) { PairState().Reset(); return false; }
        uintptr_t hair{}, arm{};
        if (!ReadJobIdentity(job, hair, arm) || hair != s.hair || arm != s.arm) return false;
        struct Timing { Timer& timer; uint64_t start; ~Timing() { timer.Add(Ticks()-start); } } timing{quartzNativeTimer_,bridgeStart};
        if (!quartzVariant_ || caller != reinterpret_cast<uintptr_t>(burst_) + quartzVariant_->quartzReturn) {
            PairRejected(experiment::Reject::Caller,s.inject,s.generation); return false;
        }
        const auto now = Ticks();
        if (s.generation != generation_.load(std::memory_order_acquire)) { PairRejected(experiment::Reject::Generation,s.inject,s.generation); return false; }
        if (now < s.ticks || now - s.ticks >= frequency_ / 2) { PairRejected(experiment::Reject::Expired,s.inject,s.generation); return false; }
        // A worker may have completed Quartz before a stall but never reached
        // Swing. Retire only an expired pair; a fresh duplicate still faults.
        if (PairState().owner == reinterpret_cast<uintptr_t>(this) && PairState().phase == experiment::Phase::Ready &&
            PairState().source.generation == s.generation && PairState().Expired(now,frequency_ / 2))
            PairRejected(experiment::Reject::Expired,false,s.generation);
        if (!PairState().Begin(reinterpret_cast<uintptr_t>(this),reinterpret_cast<uintptr_t>(job),s,now)) {
            PairRejected(experiment::Reject::Duplicate,s.inject,s.generation); return false;
        }
        Diagnostic d; d.actor=s.actor; d.frame=s.frame; d.time=s.time;
        void* swing = static_cast<unsigned char*>(job) + jobLayout_.swing;
        if (!NativePass(PairState().source,stream,d,nullptr,swing)) { PairRejected(experiment::Reject::Native,s.inject,s.generation); return false; }
        quartzPasses_.fetch_add(1,std::memory_order_relaxed);
        if (d.injected) quartzInjected_.fetch_add(1,std::memory_order_relaxed);
        return true;
    }
    static bool BeforeQuartzCpp(Bridge* target, void* job, void* stream, uintptr_t caller,uint64_t admittedGeneration) noexcept {
        try { return target && target->BeforeQuartz(job,stream,caller,admittedGeneration); }
        catch (...) { if (target) target->CallbackFault(admittedGeneration); return false; }
    }
    static bool BeforeQuartzGuarded(Bridge* target, void* job, void* stream, uintptr_t caller,uint64_t admittedGeneration) {
        __try { return BeforeQuartzCpp(target,job,stream,caller,admittedGeneration); }
        __except(EXCEPTION_EXECUTE_HANDLER) { if (target) target->CallbackFault(admittedGeneration); return false; }
    }
    void TryAutoEnableQuartz() {
        if (experimentReady_.load(std::memory_order_acquire)) return;
        if (owner_) {
            if (!owner_->quartzAutoAttempted_) owner_->TryAutoEnableQuartz();
            if (owner_->experimentReady_.load(std::memory_order_acquire)) {
                quartzVariant_ = owner_->quartzVariant_;
                experimentReady_.store(true, std::memory_order_release);
            }
            return;
        }
        if (quartzAutoAttempted_ || stopped_.load(std::memory_order_acquire) || !swingTarget_) return;
        quartzAutoAttempted_ = true;
        EnableQuartzExperiment();
    }
    bool PreQuartzSync(void* job, void* stream, uintptr_t caller, uint64_t admittedGeneration = 0) {
        if (!experimentReady_.load(std::memory_order_acquire) || !Observing() ||
            fault_.load(std::memory_order_acquire)) return false;
        if (!quartzVariant_ || caller != reinterpret_cast<uintptr_t>(burst_) + quartzVariant_->quartzReturn)
            return false;
        Snapshot s;
        { std::lock_guard<std::mutex> lock(mutex_); s = current_; }
        if (admittedGeneration && s.generation != admittedGeneration) return false;
        if (!s.count || !s.inject || s.beforeQuartz) return false;
        uintptr_t hair{}, arm{};
        if (!ReadJobIdentity(job, hair, arm) ||
            hair != s.hair || arm != s.arm) return false;
        const auto now = Ticks();
        if (s.generation != generation_.load(std::memory_order_acquire) ||
            now < s.ticks || now - s.ticks >= frequency_ / 2) return false;
        Diagnostic d{}; d.actor = s.actor; d.frame = s.frame; d.time = s.time;
        void* swing = static_cast<unsigned char*>(job) + jobLayout_.swing;
        return NativePass(s, stream, d, nullptr, swing);
    }
    static bool PreQuartzSyncCpp(Bridge* target, void* job, void* stream, uintptr_t caller, uint64_t admittedGeneration) noexcept {
        try { return target && target->PreQuartzSync(job, stream, caller, admittedGeneration); }
        catch (...) { return false; }
    }
    static bool PreQuartzSyncGuarded(Bridge* target, void* job, void* stream, uintptr_t caller, uint64_t admittedGeneration) {
        __try { return PreQuartzSyncCpp(target, job, stream, caller, admittedGeneration); }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    bool BeginSleeveScope(void* job,void* stream,uintptr_t caller,bool paired,uint64_t admittedGeneration=0) {
        if (!Observing() || stopped_.load(std::memory_order_acquire)) return false;
        Snapshot source;
        if (paired) source=PairState().source;
        else { std::lock_guard<std::mutex> lock(mutex_); source=current_; }
        if (admittedGeneration && source.generation!=admittedGeneration) return false;
        if (!source.count || !source.sleeveDiagnostics || (source.beforeQuartz && !paired) ||
            !quartzVariant_ || caller != reinterpret_cast<uintptr_t>(burst_)+quartzVariant_->quartzReturn || !ValidStream(stream)) return false;
        const auto now=Ticks(); uintptr_t hair{},arm{};
        if (source.generation != generation_.load(std::memory_order_acquire) || now<source.ticks || now-source.ticks>=frequency_/2 ||
            !ReadJobIdentity(job, hair, arm) || hair!=source.hair || arm!=source.arm) return false;
        SleeveProbe().Begin(source.actor,source.frame,source.time,source.generation,source.ticks,job,stream,
            source.beforeQuartz && source.inject && !fault_.load(std::memory_order_acquire));
        return true;
    }
    static bool BeginSleeveScopeCpp(Bridge* target,void* job,void* stream,uintptr_t caller,bool paired,uint64_t admittedGeneration) noexcept {
        try { return target && target->BeginSleeveScope(job,stream,caller,paired,admittedGeneration); }
        catch (...) { return false; }
    }
    static bool BeginSleeveScopeGuarded(Bridge* target,void* job,void* stream,uintptr_t caller,bool paired,uint64_t admittedGeneration) {
        __try { return BeginSleeveScopeCpp(target,job,stream,caller,paired,admittedGeneration); }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static void QuartzDetour(void* job, void* stream) {
        auto* self = self_;
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        uint64_t admittedGeneration{};
        auto* target=self->RouteJob(job,&admittedGeneration);
        const bool matched = BeforeQuartzGuarded(target,job,stream,caller,admittedGeneration);
        if (!matched && target) PreQuartzSyncGuarded(target, job, stream, caller, admittedGeneration);
        const auto generation = matched ? target->PairState().source.generation : 0;
        const bool probe=BeginSleeveScopeGuarded(target,job,stream,caller,matched,admittedGeneration);
        // Exactly one natural call; never move the engine stage under SEH.
        self->originalQuartz_(job,stream);
        if (probe) target->SleeveProbe().End();
        if (matched && !target->PairState().Finish(reinterpret_cast<uintptr_t>(target),target->generation_.load(std::memory_order_acquire)))
            target->PairRejected(experiment::Reject::Generation,false,generation);
    }
    bool BeforeSwing(void* swing, void* stream, uintptr_t caller = 0,uint64_t admittedGeneration=0,
                     uint64_t* filterGeneration=nullptr, SwingProbePose* filterPose=nullptr) {
        const auto start = Ticks();
        swingCalls_.fetch_add(1, std::memory_order_relaxed);
        if (!Observing()) return false;
        Snapshot s;
        { std::lock_guard<std::mutex> lock(mutex_); s = current_; }
        if (admittedGeneration && s.generation!=admittedGeneration) return false;
        if (!s.count) return false;
        if (s.sleeveDiagnostics && !experimentReady_.load(std::memory_order_acquire)) return false;
        uintptr_t hair{}, arm{};
        void* job = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(swing) - jobLayout_.swing);
        if (!ReadJobIdentity(job, hair, arm) || hair != s.hair || arm != s.arm) {
            identitySkips_.fetch_add(1, std::memory_order_relaxed); return false;
        }
        if (s.beforeQuartz) {
            if (!experimentReady_.load(std::memory_order_acquire)) return false;
            if (!quartzVariant_ || caller != reinterpret_cast<uintptr_t>(burst_) + quartzVariant_->swingReturn) {
                PairRejected(experiment::Reject::Caller,s.inject,s.generation); return true;
            }
            bool paired{};
            const auto reason = PairState().Check(reinterpret_cast<uintptr_t>(this),reinterpret_cast<uintptr_t>(job),
                generation_.load(std::memory_order_acquire),hair,arm,start,frequency_ / 2,paired);
            if (!paired) {
                WarmState().Prepare(reinterpret_cast<uintptr_t>(this),generation_.load(std::memory_order_acquire),start);
                // Enabling two detours can catch a wrapper already past Quartz.
                // Each worker gets a bounded forwarding-only first-pair window.
                if (reason == experiment::Reject::Missing && WarmState().MaySkipMissing(start,frequency_ / 2)) {
                    warmupSkips_.fetch_add(1,std::memory_order_relaxed); return true;
                }
                const auto rejectedGeneration = reason==experiment::Reject::Generation ? PairState().source.generation : s.generation;
                PairRejected(reason,s.inject,rejectedGeneration); return true;
            }
            s = PairState().source; PairState().Reset(); // Consume once before the first write.
        } else PairState().Reset();
        if (filterGeneration && s.inject && s.noSceneForces && !fault_.load(std::memory_order_acquire))
            *filterGeneration = s.generation;
        if (start < s.ticks || start - s.ticks >= frequency_ / 2) {
            expired_.fetch_add(1, std::memory_order_relaxed);
        } else {
            Diagnostic d; d.actor = s.actor; d.frame = s.frame; d.time = s.time;
            const bool ok = NativePass(s, stream, d, s.noSceneForces ? filterPose : nullptr, swing);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!stopped_.load(std::memory_order_acquire) &&
                    generation_.load(std::memory_order_relaxed) == s.generation) {
                    if (ok) { d.sequence = matches_.fetch_add(1, std::memory_order_relaxed) + 1; diagnostic_ = d;
                        if (filterGeneration && d.injected && s.noSceneForces) {
                            *filterGeneration = s.generation;
                            if (filterPose) filterPose->head = d;
                        }
                        if (s.beforeQuartz) {
                            pairedPasses_.fetch_add(1,std::memory_order_relaxed);
                            pairedGeneration_.store(s.generation,std::memory_order_release);
                            WarmState().Prepare(reinterpret_cast<uintptr_t>(this),s.generation,start); WarmState().paired=true;
                        }
                    }
                    else {
                        failures_.fetch_add(1, std::memory_order_relaxed);
                        if (s.inject) fault_.store(true, std::memory_order_release);
                    }
                }
            }
        }
        nativeTimer_.Add(Ticks() - start);
        return true; // Time original solver only for the two-key Actor match.
    }
    static bool BeforeSwingCpp(Bridge* target,void* swing, void* stream, uintptr_t caller,uint64_t admittedGeneration,
                               uint64_t* filterGeneration, SwingProbePose* filterPose) noexcept {
        try { return target && target->BeforeSwing(swing, stream, caller,admittedGeneration,filterGeneration,filterPose); }
        catch (...) { if (target) target->CallbackFault(admittedGeneration); return false; }
    }
    static bool BeforeSwingGuarded(Bridge* target,void* swing, void* stream, uintptr_t caller,uint64_t admittedGeneration,
                                   uint64_t* filterGeneration, SwingProbePose* filterPose) {
        __try { return BeforeSwingCpp(target,swing, stream, caller,admittedGeneration,filterGeneration,filterPose); }
        __except(EXCEPTION_EXECUTE_HANDLER) { if (target) target->CallbackFault(admittedGeneration); return false; }
    }
    void RunSwing(void* swing, void* stream, ForceFilterScope scope) {
        if (!scope.actor && !forceFilterScope_.actor) { originalSwing_(swing, stream); return; }
        const auto previous = forceFilterScope_;
        forceFilterScope_ = scope;
        __try { originalSwing_(swing, stream); }
        __finally { forceFilterScope_ = previous; }
    }
    static bool TryInstallSwingPhysicsInjector(
        const GakuSwingPhysicsServiceV1& service,
        Bridge* self,
        void* target,
        uint64_t& outRegistrationId) noexcept {
        outRegistrationId = 0;
        __try {
            GakuSwingTargetDescV1 desc{};
            desc.abiVersion = GAKU_SWING_PHYSICS_VERSION;
            desc.structSize = sizeof(desc);
            desc.target = target;
            desc.targetKind = GAKU_SWING_TARGET_BURST;
            desc.flags = GAKU_SWING_TARGET_FLAG_NONE;
            if (!service.acquireTarget || service.acquireTarget(service.context, &desc) != GAKU_OK) {
                return false;
            }
            GakuSwingPoseInjectorV1 injector{};
            injector.abiVersion = GAKU_SWING_PHYSICS_VERSION;
            injector.structSize = sizeof(injector);
            injector.injectorId = "gakuburstbridge.pose-injector";
            injector.userData = self;
            injector.target = target;
            injector.targetKindMask = GAKU_SWING_TARGET_MASK_BURST;
            injector.flags = 0u;
            injector.onBeforeProcessAnimation = &Bridge::SwingBeforeCallback;
            injector.onAfterProcessAnimation = &Bridge::SwingAfterCallback;
            uint64_t regId = 0;
            if (!service.registerPoseInjector ||
                service.registerPoseInjector(service.context, &injector, &regId) != GAKU_OK ||
                regId == 0) {
                if (service.releaseTarget) service.releaseTarget(service.context, target);
                return false;
            }
            outRegistrationId = regId;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    static void ShutdownSwingPhysicsServiceGuarded(
        const GakuSwingPhysicsServiceV1& service,
        uint64_t registrationId,
        void* target) noexcept {
        __try {
            if (registrationId && service.unregisterPoseInjector) {
                service.unregisterPoseInjector(service.context, registrationId);
            }
            if (target && service.releaseTarget) {
                service.releaseTarget(service.context, target);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static void SwingBeforeCpp(Bridge* self, void* swing, void* stream, uintptr_t caller) noexcept {
        if (swingInvokeStack_.depth >= SwingInvokeStack::InlineCapacity) {
            ++swingInvokeStack_.overflowDepth;
            return;
        }
        auto& frame = swingInvokeStack_.frames[swingInvokeStack_.depth++];
        frame = {};
        frame.previousScope = forceFilterScope_;

        const auto discoveredEntry = self->discoveredSwingEntry_.load(std::memory_order_acquire);
        if (!self->Observing() || (discoveredEntry && !self->swingCandidates_.AllowsWrapper(
                discoveredEntry, reinterpret_cast<uintptr_t>(self->burst_), caller))) {
            forceFilterScope_ = {};
            return;
        }
        void* job = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(swing) - self->jobLayout_.swing);
        uint64_t admittedGeneration{};
        auto* target = self->RouteJob(job, &admittedGeneration);
        uint64_t filterGeneration{};
        SwingProbePose* capturePose{};
        if (target && target->swingForceCaptureRequested_.load(std::memory_order_acquire)) {
            frame.hasProbePose = true;
            capturePose = &frame.probePose;
        }
        const bool matched = BeforeSwingGuarded(target, swing, stream, caller,
                                                admittedGeneration, &filterGeneration, capturePose);
        if (matched) {
            frame.matchedTarget = target;
            frame.startTicks = Ticks();
            forceFilterScope_ = filterGeneration
                ? ForceFilterScope{target, filterGeneration, capturePose}
                : ForceFilterScope{};
        } else {
            forceFilterScope_ = {};
        }
    }
    static void GAKU_CALL SwingBeforeCallback(
        void* userData,
        void*,
        void* swing,
        void* stream,
        uintptr_t callerReturnAddress,
        uint32_t) {
        auto* self = static_cast<Bridge*>(userData);
        if (!self) return;
        SwingBeforeCpp(self, swing, stream, callerReturnAddress);
    }
    static void GAKU_CALL SwingAfterCallback(
        void* userData,
        void*,
        void*,
        void*,
        uint32_t) {
        if (!userData) return;
        if (swingInvokeStack_.overflowDepth > 0) {
            --swingInvokeStack_.overflowDepth;
            return;
        }
        if (swingInvokeStack_.depth == 0) return;
        const auto& frame = swingInvokeStack_.frames[--swingInvokeStack_.depth];
        forceFilterScope_ = frame.previousScope;
        if (frame.matchedTarget) {
            frame.matchedTarget->solverTimer_.Add(Ticks() - frame.startTicks);
        }
    }
    static void SwingDetour(void* swing, void* stream) {
        auto* self = self_;
        const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        const auto discoveredEntry = self->discoveredSwingEntry_.load(std::memory_order_acquire);
        if (!self->Observing() || (discoveredEntry && !self->swingCandidates_.AllowsWrapper(
                discoveredEntry, reinterpret_cast<uintptr_t>(self->burst_), caller))) {
            self->RunSwing(swing, stream, {}); return;
        }
        void* job=reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(swing)-self->jobLayout_.swing);
        uint64_t admittedGeneration{};
        auto* target=self->RouteJob(job,&admittedGeneration);
        uint64_t filterGeneration{};
        std::optional<SwingProbePose> probePose;
        if (target && target->swingForceCaptureRequested_.load(std::memory_order_acquire)) probePose.emplace();
        auto* capturePose = probePose ? &*probePose : nullptr;
        const bool matched = BeforeSwingGuarded(target,swing, stream, caller,
                                               admittedGeneration,&filterGeneration,capturePose);
        const uint64_t start = matched ? Ticks() : 0;
        // Never manually execute or skip the engine solver. Its own behavior
        // (including an engine fault) is outside the bridge exception boundary.
        self->RunSwing(swing, stream, {matched && filterGeneration ? target : nullptr, filterGeneration, capturePose});
        if (matched) target->solverTimer_.Add(Ticks() - start);
    }
    int Reject(int result, const char* why) {
        Cancel(false);
        State(result == GBB_E_FAULT ? GBB_STATE_FAULTED : GBB_STATE_UNAVAILABLE, result, why);
        return result;
    }
public:
    explicit Bridge(bool detourOwner=true) { if (detourOwner) self_ = this; }
    int CreateContext(GbbContext* out) {
        if (!out) return GBB_E_ARGUMENT;
        *out=0;
        if (!MainThread(true)) return GBB_E_THREAD;
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        size_t available = 0;
        while (available < contexts_.size() && contexts_[available].token) ++available;
        if (available == contexts_.size()) contexts_.emplace_back();
        for (size_t i = available; i < contexts_.size(); ++i) if (!contexts_[i].token) {
            auto& slot=contexts_[i];
            if (!nextContext_) return GBB_E_CAPACITY;
            if (!slot.runtime) {
                slot.runtime=std::make_unique<Bridge>(false);
                slot.runtime->owner_=this; slot.runtime->contextSlot_=static_cast<int>(i);
            }
            auto& runtime=*slot.runtime;
            runtime.Cancel(true); runtime.FinishSwingForceCapture(); runtime.contextActor_=nullptr;
            runtime.observing_.store(true,std::memory_order_release);
            runtime.State(runtime.initialized_ ? GBB_STATE_READY : GBB_STATE_UNINITIALIZED,
                GBB_PENDING,"Actor context created; waiting for publication");
            slot.token=nextContext_++; *out=slot.token; return GBB_OK;
        }
        return GBB_E_CAPACITY;
    }
    int DestroyContext(GbbContext token) {
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& slot:contexts_) if (token && slot.token==token) {
            slot.runtime->observing_.store(false,std::memory_order_release);
            slot.runtime->Cancel(false); slot.token=0; return GBB_OK;
        }
        return GBB_E_CONTEXT;
    }
    int PublishContext(GbbContext token,const GbbFrame* frame) {
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        auto* runtime=Context(token); if (!runtime) return GBB_E_CONTEXT;
        if (frame && frame->size==sizeof(*frame) && frame->version==GBB_API_VERSION && ValidFrame(*frame)) {
            if (runtime->contextActor_ && runtime->contextActor_!=frame->actor) return GBB_E_CONTEXT;
            runtime->contextActor_=frame->actor;
        }
        const auto start=Ticks(); const int result=runtime->Publish(frame);
        runtime->PublishTiming(Ticks()-start); return result;
    }
    int ClearContext(GbbContext token,uint32_t flags) {
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        auto* runtime=Context(token); return runtime ? runtime->Clear(flags) : GBB_E_CONTEXT;
    }
    int ContextStatus(GbbContext token,GbbStatus* out) {
        // Read-only callers may race a main-thread destroy/recreate. Keep token
        // admission and the copied result in one owner-lock interval.
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& slot:contexts_) if (token && slot.token==token) return slot.runtime->Status(out);
        return GBB_E_CONTEXT;
    }
    int ContextPerf(GbbContext token,GbbPerf* out) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& slot:contexts_) if (token && slot.token==token) return slot.runtime->Perf(out);
        return GBB_E_CONTEXT;
    }
    void ContextBoundaryFault(GbbContext token) noexcept {
        try { if (auto* runtime=Context(token)) runtime->BoundaryFault(); } catch (...) {}
    }
    int SetSwingPhysicsService(const void* rawService) {
        if (owner_) return owner_->SetSwingPhysicsService(rawService);
        if (!rawService) return GBB_E_ARGUMENT;
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        const auto* header = static_cast<const GakuServiceHeader*>(rawService);
        if (header->abiVersion != GAKU_SWING_PHYSICS_VERSION) return GBB_E_VERSION;
        if (header->structSize < sizeof(GakuSwingPhysicsServiceV1)) return GBB_E_ARGUMENT;
        GakuSwingPhysicsServiceV1 candidate{};
        std::memcpy(&candidate, rawService, sizeof(candidate));
        if (!candidate.acquireTarget || !candidate.releaseTarget ||
            !candidate.registerPoseInjector || !candidate.unregisterPoseInjector) {
            return GBB_E_ARGUMENT;
        }
        if (candidate.getCapabilities) {
            const uint32_t caps = candidate.getCapabilities(candidate.context);
            if ((caps & GAKU_SWING_CAP_POSE_INJECTOR) == 0) return GBB_E_UNAVAILABLE;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        if (swingTarget_) {
            if (hasSwingPhysicsService_ &&
                swingPhysicsService_.context == candidate.context &&
                swingPhysicsService_.acquireTarget == candidate.acquireTarget &&
                swingPhysicsService_.releaseTarget == candidate.releaseTarget &&
                swingPhysicsService_.registerPoseInjector == candidate.registerPoseInjector &&
                swingPhysicsService_.unregisterPoseInjector == candidate.unregisterPoseInjector) {
                return GBB_OK;
            }
            return GBB_E_UNAVAILABLE;
        }
        swingPhysicsService_ = candidate;
        hasSwingPhysicsService_ = true;
        return GBB_OK;
    }
    int Configure(const GbbConfig* config) {
        if (!config || config->size != sizeof(*config)) return GBB_E_ARGUMENT;
        if (config->version != GBB_API_VERSION) return GBB_E_VERSION;
        for (auto reserved : config->reserved) if (reserved) return GBB_E_ARGUMENT;
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_) return GBB_E_SHUTDOWN;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
            log_ = config->log; logContext_ = config->log_context;
        }
        Clock(); return GBB_OK;
    }
    static bool ValidFrame(const GbbFrame& f) {
        if (f.size != sizeof(f) || !f.actor || !f.animator || !f.bone_count || f.bone_count > GBB_MAX_BONES ||
            f.flags & ~(GBB_FRAME_INJECT | GBB_FRAME_WORLD_DIAGNOSTICS | GBB_FRAME_BEFORE_QUARTZ |
                        GBB_FRAME_SLEEVE_DIAGNOSTICS | GBB_FRAME_NO_SCENE_FORCES) || !std::isfinite(f.clip_time)) return false;
        bool head{}, hips{};
        for (uint32_t i = 0; i < f.bone_count; ++i) {
            const auto& b = f.bones[i];
            if (!b.transform || b.humanoid_id < 0 || b.humanoid_id >= 64 ||
                b.flags & ~GBB_BONE_WORLD_VALID || !ValidQuat(b.local_rotation) || !ValidVec(b.local_position)) return false;
            for (uint32_t j = 0; j < i; ++j)
                if (f.bones[j].transform == b.transform || f.bones[j].humanoid_id == b.humanoid_id) return false;
            head |= b.humanoid_id == 10; hips |= b.humanoid_id == 0;
        }
        return head && hips;
    }
    int Publish(const GbbFrame* frame) {
        if (!MainThread(true)) return GBB_E_THREAD;
        if (stopped_) return GBB_E_SHUTDOWN;
        if (!frame || frame->size != sizeof(*frame)) return Reject(GBB_E_ARGUMENT, "Publish rejected: invalid structure size");
        if (frame->version != GBB_API_VERSION) return Reject(GBB_E_VERSION, "Publish rejected: unsupported API version");
        if (!ValidFrame(*frame)) return Reject(GBB_E_ARGUMENT, "Publish rejected: invalid bone pose or frame");
        if (failedInitialization_) return GBB_E_UNAVAILABLE;
        if (fault_.load(std::memory_order_acquire)) return Reject(GBB_E_FAULT, "Native stream fault latched; injection disabled until explicit reset");
        if (!initialized_ && !Initialize()) {
            failedInitialization_ = true;
            return Reject(GBB_E_UNAVAILABLE, initializationFailure_);
        }
        if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
        Snapshot next;
        if (!BuildSnapshot(*frame, next)) return Reject(GBB_E_BINDING, "Actor rig or transform binding unavailable");
        if (!UniqueSnapshot(next)) return Reject(GBB_E_BINDING, "Actor double fingerprint aliases another context");
        // Managed calls above run on the main thread without this mutex.
        { std::lock_guard<std::mutex> lock(mutex_);
          if (stopped_.load(std::memory_order_acquire)) return GBB_E_SHUTDOWN;
          // Rebinding invalidates in-flight snapshots from the prior Actor or
          // hierarchy even if a host forgot an explicit Clear at the boundary.
          const bool changed = current_.count && (current_.actor != next.actor || current_.animator != next.animator ||
              current_.rig != next.rig || current_.hair != next.hair || current_.arm != next.arm ||
              current_.count != next.count || current_.transforms != next.transforms
              || current_.inject != next.inject || current_.beforeQuartz != next.beforeQuartz || current_.sleeveDiagnostics != next.sleeveDiagnostics ||
              current_.noSceneForces != next.noSceneForces ||
              (next.beforeQuartz && experiment::TimelineBoundary(current_.frame,current_.time,next.frame,next.time))
              );
          if (changed) { generation_.fetch_add(1, std::memory_order_release); diagnostic_ = {}; }
          next.generation = generation_.load(std::memory_order_relaxed); current_ = next; }
        if (!Discover()) {
            if (failedInitialization_) {
                return Reject(GBB_E_UNAVAILABLE, "Native bridge unavailable: verified Swing caller or hook not available");
            }
            return GBB_PENDING;
        }
        const bool inject = (frame->flags & GBB_FRAME_INJECT) != 0;
        if (next.noSceneForces) InstallSceneForceFilter();
        if (inject && !next.beforeQuartz && !next.sleeveDiagnostics) TryAutoEnableQuartz();
        if (next.beforeQuartz || next.sleeveDiagnostics) {
            if (!EnableQuartzExperiment()) return Reject(GBB_E_UNAVAILABLE,"BeforeQuartz experiment rejected: verified entry unavailable; OFF path remains available");
            if (next.sleeveDiagnostics && !SleeveProbe().Install(meta_,burst_,quartzVariant_))
                return Reject(GBB_E_UNAVAILABLE,"Sleeve muscle diagnostics rejected: actual reader entry unavailable; diagnostic OFF remains available");
        }
        if (next.beforeQuartz) {
            const int awaiting=AwaitExperimentPair();
            if (awaiting != GBB_OK) return fault_.load(std::memory_order_acquire) ? GBB_E_FAULT : awaiting;
        }
        State(inject ? GBB_STATE_INJECTING : GBB_STATE_OBSERVING, GBB_OK,
              next.beforeQuartz ? "EXPERIMENTAL BeforeQuartz + Swing same-source injection enabled" :
              inject ? "Native stream injection enabled; BeforeQuartz experiment OFF" : "Native stream observation enabled");
        return GBB_OK;
    }
    int AwaitExperimentPair() {
        const auto generation=generation_.load(std::memory_order_acquire), now=Ticks();
        if (experimentGeneration_.load(std::memory_order_acquire) != generation) {
            experimentStarted_.store(now,std::memory_order_release);
            experimentGeneration_.store(generation,std::memory_order_release);
        }
        if (pairedGeneration_.load(std::memory_order_acquire) == generation) return GBB_OK;
        if (now-experimentStarted_.load(std::memory_order_acquire) >= frequency_*2) {
            return Reject(GBB_E_UNAVAILABLE,"EXPERIMENTAL before-Quartz did not form a complete pair within 2 seconds; fallback required");
        } else State(GBB_STATE_DISCOVERING,GBB_PENDING,"EXPERIMENTAL before-Quartz awaiting first complete pair; forwarding warm-up is not native success");
        return GBB_PENDING;
    }
    int Clear(uint32_t flags) {
        if (flags & ~GBB_CLEAR_RESET_FAULT) return GBB_E_ARGUMENT;
        if (!MainThread(false)) return GBB_E_THREAD;
        if (stopped_) return GBB_E_SHUTDOWN;
        Cancel((flags & GBB_CLEAR_RESET_FAULT) != 0);
        if (fault_.load(std::memory_order_acquire)) State(GBB_STATE_FAULTED, GBB_E_FAULT, "Native stream fault remains latched");
        else if (failedInitialization_) State(GBB_STATE_UNAVAILABLE, GBB_E_UNAVAILABLE, "Native profile unavailable for this process");
        else State(swingTarget_ ? GBB_STATE_READY : initialized_ ? GBB_STATE_DISCOVERING : GBB_STATE_UNINITIALIZED,
                   swingTarget_ ? GBB_OK : GBB_PENDING, "Published actor cleared");
        return GBB_OK;
    }
    int Shutdown() {
        // Host shutdown can run on a QuitGuard worker or under DLL detach.
        // Never call Unity, a host callback, or MinHook's thread suspension here.
        // Retained detours become forwarding-only until process exit.
        stopped_.store(true, std::memory_order_release);
        observing_.store(false, std::memory_order_release);
        bool releaseService = false;
        GakuSwingPhysicsServiceV1 service{};
        uint64_t registrationId{};
        void* registeredTarget{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (state_ == GBB_STATE_SHUTDOWN) return GBB_OK;
            generation_.fetch_add(1, std::memory_order_release);
            current_ = {}; diagnostic_ = {};
            log_ = nullptr; logContext_ = nullptr;
            state_ = GBB_STATE_SHUTDOWN; result_ = GBB_E_SHUTDOWN;
            std::snprintf(detail_, sizeof(detail_), "%s", "Native bridge shut down; inert hooks and trampolines retained");
            for (auto& slot:contexts_) if (slot.runtime) slot.runtime->Shutdown();
            if (!owner_ && usingSwingPhysicsService_) {
                releaseService = true;
                service = swingPhysicsService_;
                registrationId = swingPhysicsRegistrationId_;
                registeredTarget = swingPhysicsTarget_;
                usingSwingPhysicsService_ = false;
                swingPhysicsRegistrationId_ = 0;
                swingPhysicsTarget_ = nullptr;
            }
            hasSwingPhysicsService_ = false;
            swingPhysicsService_ = {};
        }
        if (releaseService) {
            ShutdownSwingPhysicsServiceGuarded(service, registrationId, registeredTarget);
        }
        return GBB_OK;
    }
    int Status(GbbStatus* out) {
        if (!out || out->size != sizeof(*out)) return GBB_E_ARGUMENT;
        if (out->version != GBB_API_VERSION) return GBB_E_VERSION;
        GbbStatus s{}; s.size = sizeof(s); s.version = GBB_API_VERSION;
        { std::lock_guard<std::mutex> lock(mutex_);
          s.state = state_; s.last_result = result_; const auto& d = diagnostic_;
          s.sequence = d.sequence; s.actor = d.actor; s.source_frame = d.frame; s.clip_time = d.time;
          s.delta_time = d.dt; s.writes = d.writes; s.injected = d.injected; s.world_valid = d.worldValid;
          s.head_before = d.before; s.head_target = d.target; s.head_after = d.after;
          std::memcpy(s.world_before, d.worldBefore.data(), sizeof(s.world_before));
          std::memcpy(s.world_target, d.worldTarget.data(), sizeof(s.world_target));
          std::memcpy(s.world_after, d.worldAfter.data(), sizeof(s.world_after));
          std::memcpy(s.detail, detail_, sizeof(s.detail));
          if (current_.noSceneForces && state_ == GBB_STATE_INJECTING &&
              !fault_.load(std::memory_order_acquire)) {
              const auto* readerOwner = owner_ ? owner_ : this;
              const char* filter = filteredForceGeneration_ == current_.generation ? "scene_forces_filtered" :
                  readerOwner->sceneForceStatus_.load(std::memory_order_acquire);
              std::snprintf(s.detail, sizeof(s.detail), "%s", filter);
          } }
        s.main_thread_id = mainThread_.load(); s.generation = generation_.load();
        s.matched_passes = matches_.load(); s.failed_passes = failures_.load(); s.swing_calls = swingCalls_.load();
        s.injection_fault = fault_.load(std::memory_order_acquire);
        if (s.injection_fault && s.state != GBB_STATE_SHUTDOWN) { s.state = GBB_STATE_FAULTED; s.last_result = GBB_E_FAULT; }
        std::snprintf(s.profile, sizeof(s.profile), "%s", (owner_ ? owner_ : this)->activeProfile_.load(std::memory_order_acquire));
        *out = s; return GBB_OK;
    }
    uint64_t Ns(uint64_t ticks) const {
        const auto frequency = frequency_.load(std::memory_order_relaxed);
        return frequency ? (ticks / frequency) * 1000000000ull + (ticks % frequency) * 1000000000ull / frequency : 0;
    }
    void AppendAbiReport(std::string& json) {
        // Explicit DumpTraces only, on the Unity main thread. Initialization
        // may have rejected a layout: report real metadata anyway, without
        // enabling a hook, binding a Transform, or changing approval state.
        if (!metadataLoaded_) metadataLoaded_ = meta_.Load();
        const bool available = metadataLoaded_ && meta_.classFields && meta_.fieldName;
        json += ",\n  \"metadata_report_available\": "; json += available ? "true" : "false";
        json += ",\n  \"observation_source\": \"Explicit main-thread IL2CPP metadata enumeration; offsets are raw boxed offsets\"";
        json += ",\n  \"profile_assumptions\": {\"boxed_header_size\":" + std::to_string(profile::BoxHeader) + "}";
        json += ",\n  \"field_offsets_basis\": \"Unboxed field maps subtract the profile boxed-header assumption; this report does not independently prove that assumption\"";
        std::string observed = "{\"pointer_size\":" + std::to_string(sizeof(void*));
        std::string classes = "[";
        if (available) {
            struct Target { const char* assembly; const char* name; const char* space; const char* group; const char* sizeKey; uint32_t fieldLimit; };
            const Target targets[] = {
                {"UnityEngine.AnimationModule.dll","AnimationStream","UnityEngine.Animations","stream_fields_unboxed","stream_value_size",64},
                {"UnityEngine.AnimationModule.dll","TransformStreamHandle","UnityEngine.Animations","handle_fields_unboxed","handle_value_size",64},
                {"campus-submodule.Runtime.dll","CampusActorAnimationJob","ActorAnimation","job_fields_unboxed",nullptr,64},
                {"ActorAnimation.Runtime.dll","ActorAnimationSwingJobSkeleton","ActorAnimation","swing_fields_unboxed",nullptr,64},
                {"ActorAnimation.Runtime.dll","ActorAnimationManagePropertyData","ActorAnimation","manage_property_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorSwingJobDynamicBone","ActorAnimation","dynamic_bone_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorSwingJobStaticBone","ActorAnimation","static_bone_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorSwingJobChainBone","ActorAnimation","chain_bone_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorSwingJobBreastBone","ActorAnimation","breast_bone_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorSwingJobSeatDynamicCorrection","ActorAnimation","seat_correction_fields_unboxed",nullptr,160},
                {"ActorAnimation.Runtime.dll","ActorAnimationQuartzDriverHairJobBone","ActorAnimation","quartz_hair_bone_fields_unboxed",nullptr,160}
            };
            bool firstClass = true;
            for (const auto& target : targets) {
                void* klass = meta_.Class(target.assembly, target.space, target.name);
                if (!firstClass) classes += ','; firstClass = false;
                const std::string fullName = std::string(target.space) + "." + target.name;
                classes += "\n    {\"full_name\":" + JsonString(fullName.c_str()) + ",\"assembly\":" + JsonString(target.assembly);
                classes += ",\"available\":"; classes += klass ? "true" : "false";
                if (!klass) { classes += ",\"fields\":[]}"; continue; }
                uint32_t alignment{}; const int size = meta_.valueSize(klass, &alignment);
                classes += ",\"value_size\":" + std::to_string(size) + ",\"alignment\":" + std::to_string(alignment);
                if (target.sizeKey) observed += ',' + JsonString(target.sizeKey) + ':' + std::to_string(size);
                std::string offsets = "{";
                classes += ",\"fields\":[";
                void* iterator{}; uint32_t count{}; bool firstOffset = true;
                for (; count < target.fieldLimit; ++count) {
                    void* field = meta_.classFields(klass, &iterator);
                    if (!field) break;
                    const char* name = meta_.fieldName(field);
                    const int offset = meta_.fieldOffset(field);
                    const uint32_t flags = meta_.fieldFlags(field);
                    void* type = meta_.fieldType(field);
                    const int code = type ? meta_.typeCode(type) : -1;
                    std::unique_ptr<char, decltype(meta_.freeName)> typeName(
                        type && meta_.typeName ? meta_.typeName(type) : nullptr, meta_.freeName);
                    if (count) classes += ',';
                    classes += "{\"name\":" + JsonString(name) + ",\"type\":" + JsonString(typeName.get()) +
                        ",\"type_code\":" + std::to_string(code) + ",\"offset\":" + std::to_string(offset) +
                        ",\"raw_boxed_offset\":" + std::to_string(offset) + ",\"flags\":" + std::to_string(flags) +
                        ",\"static\":" + ((flags & 0x10) ? "true" : "false") + "}";
                    if (name && !(flags & 0x10) && offset >= profile::BoxHeader) {
                        if (!firstOffset) offsets += ','; firstOffset = false;
                        offsets += JsonString(name) + ':' + std::to_string(offset - profile::BoxHeader);
                    }
                }
                const bool truncated = count == target.fieldLimit && meta_.classFields(klass, &iterator) != nullptr;
                classes += "],\"field_limit\":" + std::to_string(target.fieldLimit) + ",\"fields_truncated\":";
                classes += truncated ? "true}" : "false}";
                offsets += '}'; observed += ',' + JsonString(target.group) + ':' + offsets;
            }
        }
        observed += '}'; classes += "\n  ]";
        json += ",\n  \"observed\": " + observed + ",\n  \"abi_classes\": " + classes;
    }
    int Perf(GbbPerf* out) {
        if (!out || out->size != sizeof(*out)) return GBB_E_ARGUMENT;
        if (out->version != GBB_API_VERSION) return GBB_E_VERSION;
        GbbPerf p{}; p.size = sizeof(p); p.version = GBB_API_VERSION; p.qpc_frequency = frequency_;
#define GBB_TIMER(prefix, timer) \
        p.prefix##_calls = timer.calls.load(); p.prefix##_total_ns = Ns(timer.total.load()); \
        p.prefix##_last_ns = Ns(timer.last.load()); p.prefix##_max_ns = Ns(timer.maximum.load())
        GBB_TIMER(publish, publishTimer_);
        p.native_passes = nativeTimer_.calls.load(); p.native_total_ns = Ns(nativeTimer_.total.load());
        p.native_last_ns = Ns(nativeTimer_.last.load()); p.native_max_ns = Ns(nativeTimer_.maximum.load());
        GBB_TIMER(solver, solverTimer_);
#undef GBB_TIMER
        p.failed_passes = failures_.load(); p.expired_skips = expired_.load();
        p.identity_skips = identitySkips_.load(); p.delta_probe_calls = probeCalls_.load();
        *out = p; return GBB_OK;
    }
    void ArmSwingForceCapture(uint64_t deadline) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!current_.count || !current_.noSceneForces) return;
        swingForceCapture_ = std::make_unique<SwingForceCapture>();
        swingForceCapture_->deadline = deadline;
        swingForceCaptureRequested_.store(true,std::memory_order_release);
    }
    void AppendSwingForceSamples(std::string& json, GbbContext token) {
        std::unique_ptr<SwingForceCapture> capture;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!swingForceCapture_) return;
            capture = std::make_unique<SwingForceCapture>(*swingForceCapture_);
        }
        if (!json.empty() && json.back() != '[') json += ',';
        json += "{\"token\":" + std::to_string(token) + ",\"dropped\":" +
            std::to_string(capture->dropped) + ",\"samples\":[";
        for (size_t i=0;i<capture->count;++i) {
            const auto& sample = capture->samples[i];
            const auto& pose = sample.pose.head;
            if (i) json += ',';
            char buffer[256];
            std::snprintf(buffer,sizeof(buffer),
                "{\"qpc_ticks\":%llu,\"generation\":%llu,\"actor\":\"0x%llx\",\"source_frame\":%d,\"sequence\":%llu,\"clip_time\":",
                sample.ticks,sample.generation,static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(pose.actor)),
                pose.frame,pose.sequence);
            json += buffer;
            AppendFloat(json,pose.time);
            json += ",\"stream_dt\":"; AppendFloat(json,pose.dt);
            json += ",\"head_before\":"; AppendQuaternion(json,pose.before);
            json += ",\"head_target\":"; AppendQuaternion(json,pose.target);
            json += ",\"head_after_injection\":"; AppendQuaternion(json,pose.after);
            json += ",\"hips_before\":";
            if (sample.pose.hipsBeforeValid) AppendQuaternion(json,sample.pose.hipsBefore); else json += "null";
            json += ",\"hips_target\":"; AppendQuaternion(json,sample.pose.hipsTarget);
            json += ",\"hips_after_injection\":";
            if (sample.pose.hipsAfterValid) AppendQuaternion(json,sample.pose.hipsAfter); else json += "null";
            const auto hipPosition = sample.pose.hipsTargetPosition;
            json += ",\"hips_target_position\":";
            AppendFloats(json,std::array{hipPosition.x,hipPosition.y,hipPosition.z});
            json += sample.filtered ? ",\"filtered\":true,\"raw_forces\":" : ",\"filtered\":false,\"raw_forces\":";
            if (sample.valid) AppendFloats(json,sample.raw); else json += "null";
            json += '}';
        }
        json += "]}";
    }
    void FinishSwingForceCapture() {
        std::lock_guard<std::mutex> lock(mutex_);
        swingForceCaptureRequested_.store(false,std::memory_order_release);
        swingForceCapture_.reset();
    }
    void ToggleSwingForceCapture() {
        const bool collecting = swingForceCaptureOpen_;
        const auto deadline = Ticks() + frequency_.load(std::memory_order_relaxed) * 7;
        const auto toggle = [collecting, deadline](Bridge& runtime) {
            if (collecting) runtime.FinishSwingForceCapture();
            else runtime.ArmSwingForceCapture(deadline);
        };
        toggle(*this);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& slot:contexts_) if (slot.token) toggle(*slot.runtime);
        }
        swingForceCaptureOpen_ = !collecting;
    }
    int DumpTraces(const wchar_t* path) {
        if (!MainThread(false)) return GBB_E_THREAD;
        if (!path) return GBB_E_ARGUMENT;
        const auto length = std::wcslen(path);
        const bool drive = length >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') ||
            (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
        const bool unc = length >= 5 && path[0] == L'\\' && path[1] == L'\\' && path[2] != L'?' && path[2] != L'.';
        if ((!drive && !unc) || length > 32700) return GBB_E_ARGUMENT;
        std::array<DeltaTrace,32> traces;
        Snapshot source;
        uint32_t state; int result;
        { std::lock_guard<std::mutex> lock(mutex_); traces = traces_; source = current_; state = state_; result = result_; }
        std::string json;
        json.reserve(12000);
        char buffer[1024];
        std::snprintf(buffer, sizeof(buffer),
            "{\n  \"schema_version\": 1,\n  \"api_version\": %u,\n  \"profile\": \"%s\",\n"
            "  \"burst_image_base\": \"0x%llx\",\n  \"burst_image_size\": \"0x%x\",\n"
            "  \"swing_discovery\": {\"verified_metadata\": %s, \"candidates\": %u, "
            "\"hair_offset\": %d, \"arm_offset\": %d, \"swing_offset\": %d, \"clock_offset\": %d},\n"
            "  \"state\": %u,\n  \"last_result\": %d,\n  \"trace_capacity\": 32,\n"
            "  \"dropped_traces\": %llu,\n  \"delta_probe_calls\": %llu,\n  \"traces\": [",
            GBB_API_VERSION, activeProfile_.load(std::memory_order_acquire), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(burst_)),
            burstSize_, discoveredLayoutVerified_ ? "true" : "false", swingCandidates_.count,
            jobLayout_.hair, jobLayout_.arm, jobLayout_.swing, jobLayout_.time,
            state, result, static_cast<unsigned long long>(droppedTraces_.load()),
            static_cast<unsigned long long>(probeCalls_.load()));
        json += buffer;
        bool first = true;
        for (const auto& trace : traces) {
            if (!trace.calls) continue;
            char values[3][48];
            const float floats[] = {trace.first, trace.minimum, trace.maximum};
            for (int i=0;i<3;++i) {
                if (std::isfinite(floats[i])) std::snprintf(values[i],sizeof(values[i]),"%.9g",floats[i]);
                else std::snprintf(values[i],sizeof(values[i]),"null");
            }
            std::snprintf(buffer,sizeof(buffer),
                "%s\n    {\"caller_rva\":\"0x%llx\",\"function_begin_rva\":\"0x%llx\",\"function_end_rva\":\"0x%llx\","
                "\"calls\":%llu,\"delta_first\":%s,\"delta_min\":%s,\"delta_max\":%s,\"first_thread\":%lu,\"last_thread\":%lu}",
                first ? "" : ",", static_cast<unsigned long long>(trace.caller), static_cast<unsigned long long>(trace.begin),
                static_cast<unsigned long long>(trace.end), static_cast<unsigned long long>(trace.calls),
                values[0],values[1],values[2],trace.firstThread,trace.lastThread);
            json += buffer; first = false;
        }
        json += "\n  ]";
        json += ",\n  \"before_quartz_experiment\": {\"compiled\":true,\"ready\":";
        json += experimentReady_.load() ? "true" : "false";
        json += ",\"enabled\":"; json += source.beforeQuartz ? "true" : "false";
        json += ",\"qpc_frequency\":" + std::to_string(frequency_.load()) +
            ",\"quartz_passes\":" + std::to_string(quartzPasses_.load()) +
            ",\"quartz_injected_passes\":" + std::to_string(quartzInjected_.load()) +
            ",\"paired_swing_passes\":" + std::to_string(pairedPasses_.load()) +
            ",\"warmup_skips\":" + std::to_string(warmupSkips_.load()) +
            ",\"quartz_bridge_calls\":" + std::to_string(quartzNativeTimer_.calls.load()) +
            ",\"quartz_bridge_total_ns\":" + std::to_string(Ns(quartzNativeTimer_.total.load())) +
            ",\"quartz_bridge_max_ns\":" + std::to_string(Ns(quartzNativeTimer_.maximum.load())) + ",\"rejected\":{";
        const char* reasons[] = {"missing","duplicate","phase","generation","identity","expired","caller","native"};
        for (unsigned n=0;n<static_cast<unsigned>(experiment::Reject::Count);++n) {
            if (n) json += ',';
            json += JsonString(reasons[n]) + ':' + std::to_string(pairRejects_[n].load());
        }
        json += "}}";
        sleeveProbe_.AppendJson(json);
        json += ",\n  \"actor_contexts\": [";
        {
            std::lock_guard<std::mutex> lock(mutex_);
            bool firstContext=true;
            for (auto& slot:contexts_) if (slot.token) {
                auto& runtime=*slot.runtime;
                GbbStatus actorStatus{}; actorStatus.size=sizeof(actorStatus); actorStatus.version=GBB_API_VERSION;
                runtime.Status(&actorStatus);
                Snapshot actorSource;
                { std::lock_guard<std::mutex> contextLock(runtime.mutex_); actorSource=runtime.current_; }
                std::snprintf(buffer,sizeof(buffer),
                    "%s{\"token\":%llu,\"actor\":\"0x%llx\",\"generation\":%llu,\"state\":%u,\"injection_fault\":%u,"
                    "\"source_frame\":%d,\"hair_fingerprint\":\"0x%llx\",\"arm_fingerprint\":\"0x%llx\","
                    "\"matched_passes\":%llu,\"writes\":%u,\"before_quartz\":%s,\"quartz_passes\":%llu,\"paired_swing_passes\":%llu}",
                    firstContext ? "" : ",",static_cast<unsigned long long>(slot.token),
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(actorSource.actor)),
                    static_cast<unsigned long long>(actorStatus.generation),actorStatus.state,actorStatus.injection_fault,
                    actorStatus.source_frame,static_cast<unsigned long long>(actorSource.hair),
                    static_cast<unsigned long long>(actorSource.arm),static_cast<unsigned long long>(actorStatus.matched_passes),
                    actorStatus.writes,actorSource.beforeQuartz ? "true" : "false",
                    static_cast<unsigned long long>(runtime.quartzPasses_.load()),
                    static_cast<unsigned long long>(runtime.pairedPasses_.load()));
                json+=buffer; firstContext=false;
            }
        }
        json += "]";
        json += ",\n  \"swing_force_probe\":{\"phase\":";
        json += swingForceCaptureOpen_ ? "\"captured\"" : "\"armed\"";
        json += ",\"window_seconds\":7,\"capacity_per_context\":" + std::to_string(SwingForceCapture::Capacity) +
            ",\"force_order\":[\"globalForce.x\",\"globalForce.y\",\"globalForce.z\","
            "\"windDirection.x\",\"windDirection.y\",\"windDirection.z\","
            "\"windPower\",\"windFluctuation\",\"windWaveAmplitude\",\"windWaveFrequency\",\"windWavePhase\","
            "\"windRangeMax\",\"windRangeMin\",\"windRangeFrequency\",\"windRangePhase\",\"randomPower\",\"randomFluctuation\"],"
            "\"contexts\":[";
        if (swingForceCaptureOpen_) {
            AppendSwingForceSamples(json,0);
            std::vector<std::pair<GbbContext, Bridge*>> currentContexts;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto& slot:contexts_) if (slot.token) currentContexts.emplace_back(slot.token, slot.runtime.get());
            }
            for (auto [token,runtime]:currentContexts) runtime->AppendSwingForceSamples(json,token);
        }
        json += "]}";
        AppendAbiReport(json);
        json += "\n}\n";
        // Explicit main-thread export; no file I/O ever runs in a detour.
        HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return GBB_E_IO;
        DWORD written{};
        const bool ok = WriteFile(file, json.data(), static_cast<DWORD>(json.size()), &written, nullptr) && written == json.size();
        const bool closed = CloseHandle(file) != 0;
        if (!ok || !closed) return GBB_E_IO;
        ToggleSwingForceCapture();
        return GBB_OK;
    }
    void PublishTiming(uint64_t elapsed) noexcept { publishTimer_.Add(elapsed); }
    void BoundaryFault() noexcept {
        if (!stopped_.load(std::memory_order_acquire)) {
            fault_.store(true, std::memory_order_release); generation_.fetch_add(1, std::memory_order_release);
        }
    }
};
Bridge* Bridge::self_{};
thread_local Bridge::ForceFilterScope Bridge::forceFilterScope_{};
thread_local Bridge::SwingInvokeStack Bridge::swingInvokeStack_{};
thread_local experiment::Pair<Snapshot> Bridge::pair_{};
thread_local experiment::WarmState Bridge::warm_{};
thread_local std::deque<experiment::Pair<Snapshot>> Bridge::contextPairs_{};
thread_local std::deque<experiment::WarmState> Bridge::contextWarm_{};
Bridge instance;

// Separate C++ and SEH boundaries keep host ABI calls exception-free without
// depending on /EHa or putting destructible C++ objects in an __try function.
template<class F> int CppBoundary(F fn) noexcept {
    try { return fn(); }
    catch (...) { instance.BoundaryFault(); return GBB_E_FAULT; }
}
int GBB_CALL SetSwingPhysicsService(const void* service) {
    __try { return CppBoundary([=] { return instance.SetSwingPhysicsService(service); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
int GBB_CALL Configure(const GbbConfig* config) {
    __try { return CppBoundary([=] { return instance.Configure(config); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.BoundaryFault(); return GBB_E_FAULT; }
}
int PublishInner(const GbbFrame* frame) {
    __try { return CppBoundary([=] { return instance.Publish(frame); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.BoundaryFault(); return GBB_E_FAULT; }
}
int GBB_CALL Publish(const GbbFrame* frame) {
    const auto start = Ticks(); const int result = PublishInner(frame);
    instance.PublishTiming(Ticks() - start); return result;
}
int GBB_CALL Clear(uint32_t flags) {
    __try { return CppBoundary([=] { return instance.Clear(flags); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.BoundaryFault(); return GBB_E_FAULT; }
}
int GBB_CALL Status(GbbStatus* status) {
    __try { return CppBoundary([=] { return instance.Status(status); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
int GBB_CALL Perf(GbbPerf* perf) {
    __try { return CppBoundary([=] { return instance.Perf(perf); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
int GBB_CALL Shutdown() {
    __try { return CppBoundary([] { return instance.Shutdown(); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.BoundaryFault(); return GBB_E_FAULT; }
}
int DumpTracesCpp(const wchar_t* path) noexcept {
    try { return instance.DumpTraces(path); }
    catch (...) { return GBB_E_IO; }
}
int GBB_CALL DumpTraces(const wchar_t* path) {
    __try { return DumpTracesCpp(path); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
int GBB_CALL CreateContext(GbbContext* out) {
    __try { return CppBoundary([=] { return instance.CreateContext(out); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
template<class F> int ContextBoundary(GbbContext token,F fn) noexcept {
    try { return fn(); }
    catch (...) { instance.ContextBoundaryFault(token); return GBB_E_FAULT; }
}
template<class F> int ReadContextBoundary(F fn) noexcept {
    try { return fn(); } catch (...) { return GBB_E_ARGUMENT; }
}
int GBB_CALL DestroyContext(GbbContext token) {
    __try { return ContextBoundary(token,[=] { return instance.DestroyContext(token); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.ContextBoundaryFault(token); return GBB_E_FAULT; }
}
int GBB_CALL PublishContext(GbbContext token,const GbbFrame* frame) {
    __try { return ContextBoundary(token,[=] { return instance.PublishContext(token,frame); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.ContextBoundaryFault(token); return GBB_E_FAULT; }
}
int GBB_CALL ClearContext(GbbContext token,uint32_t flags) {
    __try { return ContextBoundary(token,[=] { return instance.ClearContext(token,flags); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { instance.ContextBoundaryFault(token); return GBB_E_FAULT; }
}
int GBB_CALL ContextStatus(GbbContext token,GbbStatus* out) {
    __try { return ReadContextBoundary([=] { return instance.ContextStatus(token,out); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
int GBB_CALL ContextPerf(GbbContext token,GbbPerf* out) {
    __try { return ReadContextBoundary([=] { return instance.ContextPerf(token,out); }); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
} // namespace gbb

extern "C" GBB_EXPORT uint32_t GBB_CALL GakuBurstBridge_SupportsSceneForceFilter() { return 1; }

extern "C" GBB_EXPORT int32_t GBB_CALL GakuBurstBridge_SetSwingPhysicsService(const void* service) {
    return gbb::SetSwingPhysicsService(service);
}

extern "C" GBB_EXPORT int32_t GBB_CALL GakuBurstBridge_GetApi(uint32_t version, void* raw) {
    __try {
        if (!raw) return GBB_E_ARGUMENT;
        auto* api=static_cast<GbbApi*>(raw);
        if (version==GBB_API_VERSION_V3) {
            auto* api3=static_cast<GbbApiV3*>(raw);
            if (api3->size!=sizeof(*api3)) return GBB_E_ARGUMENT;
            if (api3->version!=GBB_API_VERSION_V3) return GBB_E_VERSION;
            const GbbApiV3 result{sizeof(GbbApiV3),GBB_API_VERSION_V3,&gbb::Configure,
                &gbb::CreateContext,&gbb::DestroyContext,&gbb::PublishContext,&gbb::ClearContext,
                &gbb::ContextStatus,&gbb::ContextPerf,&gbb::Shutdown,&gbb::DumpTraces};
            *api3=result; return GBB_OK;
        }
        if (api->size != sizeof(*api)) return GBB_E_ARGUMENT;
        if (version != GBB_API_VERSION || api->version != GBB_API_VERSION) return GBB_E_VERSION;
        const GbbApi result{sizeof(GbbApi), GBB_API_VERSION, &gbb::Configure, &gbb::Publish,
            &gbb::Clear, &gbb::Status, &gbb::Perf, &gbb::Shutdown, &gbb::DumpTraces};
        *api = result; return GBB_OK;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return GBB_E_ARGUMENT; }
}
