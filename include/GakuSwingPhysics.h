// SPDX-License-Identifier: MIT
//
// GakuLoader Public Plugin SDK
// See the applicable MIT license notice.

#ifndef GAKU_SWING_PHYSICS_H
#define GAKU_SWING_PHYSICS_H

#include "GakuPlugin.h"
#include <stdint.h>

#ifndef GAKU_CALL
#if defined(_WIN32) && !defined(_WIN64) && !defined(__x86_64__)
#define GAKU_CALL __cdecl
#else
#define GAKU_CALL
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Cooperative two-layer hook coordination service for
   ActorAnimation.ActorAnimationSwingJobSkeleton::ProcessAnimation
   (both Managed IL2CPP method->function and Burst-compiled entry points).

   GakuLoader owns at most one process-lifetime MinHook detour per registered
   target address, captures `callerReturnAddress` (_ReturnAddress()) at detour
   entry, and dispatches two cleanly separated layers:
     - Layer 1 (Pose Injector): Before/After observers (e.g. GakuBurstBridge)
       that inspect `callerReturnAddress`, inject custom bone poses into
       `stream`, arm thread-local filter scopes, and perform guaranteed LIFO
       cleanup in `onAfterProcessAnimation` (even when Layer 2 bypasses the
       original solver).
     - Layer 2 (Physics Solver): Wrapper/Replacer (e.g. SwingPhysicsFix) that
       receives the injected `stream`, executes custom/fixed-timestep solving,
       and optionally invokes `invokeOriginal(originalContext)` zero, one, or
       multiple times. If no solver matches `target`, the host invokes the
       original game implementation directly.

   Thread safety: ProcessAnimation runs on Unity Job System worker threads as
   well as the main thread. All callbacks MUST be thread-safe and reentrant
   across concurrent worker threads. */

#define GAKU_SERVICE_SWING_PHYSICS "gakuloader.swing-physics"
#define GAKU_SWING_PHYSICS_VERSION 1u

/* Minimum number of concurrent ProcessAnimation targets a compliant host
   supports per session (accommodating multiple Burst specializations plus
   Managed entry points). */
#define GAKU_SWING_MIN_TARGET_CAPACITY 8u

typedef enum GakuSwingTargetKind {
    GAKU_SWING_TARGET_UNKNOWN = 0u,
    GAKU_SWING_TARGET_BURST   = 1u,
    GAKU_SWING_TARGET_MANAGED = 2u,
} GakuSwingTargetKind;

typedef enum GakuSwingTargetKindMask {
    GAKU_SWING_TARGET_MASK_ALL     = 0u,      /* Default: matches all target kinds */
    GAKU_SWING_TARGET_MASK_UNKNOWN = 1u << 0, /* Matches GAKU_SWING_TARGET_UNKNOWN */
    GAKU_SWING_TARGET_MASK_BURST   = 1u << 1, /* Matches GAKU_SWING_TARGET_BURST */
    GAKU_SWING_TARGET_MASK_MANAGED = 1u << 2, /* Matches GAKU_SWING_TARGET_MANAGED */
} GakuSwingTargetKindMask;

typedef enum GakuSwingTargetFlags {
    GAKU_SWING_TARGET_FLAG_NONE = 0u,
} GakuSwingTargetFlags;

typedef enum GakuSwingCapabilityFlags {
    GAKU_SWING_CAP_NONE          = 0u,
    GAKU_SWING_CAP_POSE_INJECTOR = 1u << 0, /* Layer 1 Before/After pose injector dispatch */
    GAKU_SWING_CAP_SOLVER        = 1u << 1, /* Layer 2 Wrapper/Replacer solver dispatch */
    GAKU_SWING_CAP_MULTI_TARGET  = 1u << 2, /* Multiple concurrent Burst/Managed targets */
    GAKU_SWING_CAP_LIFO_CLEANUP  = 1u << 3, /* Guaranteed LIFO onAfterProcessAnimation */
} GakuSwingCapabilityFlags;

typedef enum GakuSwingDispatchFlags {
    GAKU_SWING_DISPATCH_NONE              = 0u,
    GAKU_SWING_DISPATCH_TARGET_BURST      = 1u << 0, /* Dispatched from a Burst target */
    GAKU_SWING_DISPATCH_TARGET_MANAGED    = 1u << 1, /* Dispatched from a Managed IL2CPP target */
    GAKU_SWING_DISPATCH_HAS_SOLVER        = 1u << 2, /* A Layer 2 solver governs this call */
    GAKU_SWING_DISPATCH_ORIGINAL_INVOKED  = 1u << 3, /* After-only: original ran >= 1 time */
    GAKU_SWING_DISPATCH_ORIGINAL_BYPASSED = 1u << 4, /* After-only: solver bypassed original */
} GakuSwingDispatchFlags;

typedef void (GAKU_CALL *GakuSwingInvokeOriginalFn)(void* originalContext);

typedef void (GAKU_CALL *GakuSwingBeforeProcessAnimationFn)(
    void* userData,
    void* target,
    void* swingOrSkeleton,
    void* stream,
    uintptr_t callerReturnAddress,
    uint32_t flags);

typedef void (GAKU_CALL *GakuSwingAfterProcessAnimationFn)(
    void* userData,
    void* target,
    void* swingOrSkeleton,
    void* stream,
    uint32_t flags);

typedef void (GAKU_CALL *GakuSwingProcessAnimationFn)(
    void* userData,
    void* target,
    void* swingOrSkeleton,
    void* stream,
    uintptr_t callerReturnAddress,
    GakuSwingInvokeOriginalFn invokeOriginal,
    void* originalContext);

typedef struct GakuSwingTargetDescV1 {
    uint32_t abiVersion; /* GAKU_SWING_PHYSICS_VERSION */
    uint32_t structSize; /* sizeof(GakuSwingTargetDescV1) */
    void* target;        /* Native address of ProcessAnimation entry point */
    uint32_t targetKind; /* GakuSwingTargetKind */
    uint32_t flags;      /* GakuSwingTargetFlags (must be 0) */
} GakuSwingTargetDescV1;

typedef struct GakuSwingPoseInjectorV1 {
    uint32_t abiVersion;     /* GAKU_SWING_PHYSICS_VERSION */
    uint32_t structSize;     /* sizeof(GakuSwingPoseInjectorV1) */
    const char* injectorId;  /* Diagnostic identifier, copied immediately; may be NULL */
    void* userData;
    void* target;            /* Specific target address, or NULL to match via targetKindMask */
    uint32_t targetKindMask; /* GakuSwingTargetKindMask; 0u matches all target kinds */
    uint32_t flags;          /* Reserved flags (must be 0) */
    GakuSwingBeforeProcessAnimationFn onBeforeProcessAnimation;
    GakuSwingAfterProcessAnimationFn onAfterProcessAnimation;
} GakuSwingPoseInjectorV1;

typedef struct GakuSwingSolverV1 {
    uint32_t abiVersion;     /* GAKU_SWING_PHYSICS_VERSION */
    uint32_t structSize;     /* sizeof(GakuSwingSolverV1) */
    const char* solverId;    /* Diagnostic identifier, copied immediately; may be NULL */
    void* userData;
    void* target;            /* Specific target address, or NULL to match via targetKindMask */
    uint32_t targetKindMask; /* GakuSwingTargetKindMask; 0u matches all target kinds */
    uint32_t flags;          /* Reserved flags (must be 0) */
    GakuSwingProcessAnimationFn onProcessAnimation;
} GakuSwingSolverV1;

typedef struct GakuSwingPhysicsSnapshotV1 {
    uint32_t abiVersion;          /* GAKU_SWING_PHYSICS_VERSION */
    uint32_t structSize;          /* sizeof(GakuSwingPhysicsSnapshotV1) */
    uint32_t capabilityMask;      /* GakuSwingCapabilityFlags */
    uint32_t acquiredTargetCount; /* Distinct hooked target addresses */
    uint32_t burstTargetCount;    /* Acquired targets with GAKU_SWING_TARGET_BURST */
    uint32_t managedTargetCount;  /* Acquired targets with GAKU_SWING_TARGET_MANAGED */
    uint32_t poseInjectorCount;   /* Currently registered Layer 1 pose injectors */
    uint32_t solverCount;         /* Currently registered Layer 2 physics solvers */
    uint64_t dispatchCount;       /* Total ProcessAnimation invocations dispatched */
    uint64_t solverBypassCount;   /* Dispatches where solver skipped invokeOriginal */
} GakuSwingPhysicsSnapshotV1;

typedef struct GakuSwingPhysicsServiceV1 {
    uint32_t abiVersion; /* GAKU_SWING_PHYSICS_VERSION */
    uint32_t structSize; /* sizeof(GakuSwingPhysicsServiceV1) */
    void* context;
    uint32_t (GAKU_CALL *getCapabilities)(void* context);
    /* Acquire a shared, process-lifetime MinHook detour for `desc->target`.
       Idempotent across callers for the same target address. If an earlier
       caller passed GAKU_SWING_TARGET_UNKNOWN and a later caller supplies
       BURST or MANAGED, the host upgrades the target kind; conflicting known
       kinds return GAKU_E_CONFLICT. */
    GakuStatus (GAKU_CALL *acquireTarget)(
        void* context,
        const GakuSwingTargetDescV1* desc);
    /* Release this caller's acquisition reference on `target`. Per
       process-lifetime detour semantics, the underlying trampoline remains
       installed until process exit. */
    GakuStatus (GAKU_CALL *releaseTarget)(
        void* context,
        void* target);
    /* Register a Layer 1 Before/After pose injector. May be called before or
       after `acquireTarget`. On success writes a non-zero handle to
       `*outRegistrationId` (untouched on failure). */
    GakuStatus (GAKU_CALL *registerPoseInjector)(
        void* context,
        const GakuSwingPoseInjectorV1* injector,
        uint64_t* outRegistrationId);
    GakuStatus (GAKU_CALL *unregisterPoseInjector)(
        void* context,
        uint64_t registrationId);
    /* Register a Layer 2 Wrapper/Replacer physics solver. May be called before
       or after `acquireTarget`. At most one solver may govern a given target
       or overlapping wildcard `targetKindMask` (returns GAKU_E_CONFLICT on
       collision; a specific `target` solver takes precedence over a wildcard
       solver). On success writes a non-zero handle to `*outRegistrationId`. */
    GakuStatus (GAKU_CALL *registerSolver)(
        void* context,
        const GakuSwingSolverV1* solver,
        uint64_t* outRegistrationId);
    GakuStatus (GAKU_CALL *unregisterSolver)(
        void* context,
        uint64_t registrationId);
    /* Populate a diagnostic snapshot (`outputSize >= sizeof(GakuSwingPhysicsSnapshotV1)`).
       On failure `outSnapshot` is left untouched. */
    GakuStatus (GAKU_CALL *getSnapshot)(
        void* context,
        uint32_t outputSize,
        GakuSwingPhysicsSnapshotV1* outSnapshot);
} GakuSwingPhysicsServiceV1;

#ifdef __cplusplus
}
#endif

#endif /* GAKU_SWING_PHYSICS_H */
