#include "../src/GakuBurstBridge.cpp"
#include <cstdlib>
#include <thread>
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#expr); std::exit(1); } } while (0)
namespace gbb {
struct TestStream {
    uint32_t version{2}, padding{}; uintptr_t pointers[6]{1,1,1,1,0,1};
    GbbQuaternion q[6]{{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1}};
    GbbVector3 p[6]{};
    GbbQuaternion wq[6]{{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1},{0,0,0,1}};
    GbbVector3 wp[6]{};
    int rotations{}, positions{}, worldPositions{}, worldRotations{}; bool failResolve{};
};
static float Delta(void*) { return 1.0f / 120.0f; }
static void Resolve(Handle* h, void* raw) { h->skeleton = static_cast<TestStream*>(raw)->failResolve && h->index == 1 ? -1 : h->index; }
static void Read(Handle* h, void* raw, GbbQuaternion* out) { *out = static_cast<TestStream*>(raw)->q[h->index]; }
static void Write(Handle* h, void* raw, GbbQuaternion* q) { auto* s=static_cast<TestStream*>(raw); s->q[h->index]=*q; ++s->rotations; }
static void Position(Handle* h, void* raw, GbbVector3* p) { auto* s=static_cast<TestStream*>(raw); s->p[h->index]=*p; ++s->positions; }
static void ReadWorldPos(Handle* h, void* raw, GbbVector3* out) { *out = static_cast<TestStream*>(raw)->wp[h->index]; }
static void ReadWorldRot(Handle* h, void* raw, GbbQuaternion* out) { *out = static_cast<TestStream*>(raw)->wq[h->index]; }
static void WriteWorldPos(Handle* h, void* raw, GbbVector3* p) { auto* s=static_cast<TestStream*>(raw); s->wp[h->index]=*p; ++s->worldPositions; }
static void WriteWorldRot(Handle* h, void* raw, GbbQuaternion* q) { auto* s=static_cast<TestStream*>(raw); s->wq[h->index]=*q; ++s->worldRotations; }
static void LogCount(void* raw, int32_t, const char*) { ++*static_cast<int*>(raw); }
static void SolverCount(void*, void* raw) { ++*static_cast<int*>(raw); }
static Bridge* cancelDuringResolve{};
static void ResolveAndCancel(Handle* h, void* raw) {
    if (auto* bridge=cancelDuringResolve) {
        cancelDuringResolve=nullptr;
        std::thread stop([bridge]{ CHECK(bridge->Shutdown()==GBB_OK); }); stop.join();
    }
    Resolve(h,raw);
}
struct TestMetadataField { const char* name; int offset; uint32_t flags{}; };
static TestMetadataField metadataFields[65];
static int metadataCount;
static void* MetadataDomain() { return reinterpret_cast<void*>(1); }
static void* MetadataAssembly(void*,const char*) { return reinterpret_cast<void*>(1); }
static void* MetadataImage(void*) { return reinterpret_cast<void*>(1); }
static void* MetadataClass(void*,const char*,const char*) { return reinterpret_cast<void*>(1); }
static int MetadataSize(void*,uint32_t* alignment) { *alignment=4; return 12; }
static void* MetadataFields(void*,void** iterator) {
    auto index=reinterpret_cast<uintptr_t>(*iterator);
    if (index>=static_cast<uintptr_t>(metadataCount)) return nullptr;
    *iterator=reinterpret_cast<void*>(index+1); return &metadataFields[index];
}
static const char* MetadataName(void* raw) { return static_cast<TestMetadataField*>(raw)->name; }
static int MetadataOffset(void* raw) { return static_cast<TestMetadataField*>(raw)->offset; }
static uint32_t MetadataFlags(void* raw) { return static_cast<TestMetadataField*>(raw)->flags; }
static void* MetadataType(void*) { return reinterpret_cast<void*>(1); }
static int MetadataTypeCode(void*) { return 8; }
struct BridgeTestAccess {
    static void Run() {
        Bridge b; b.Clock(); b.originalDelta_ = &Delta; b.resolve_ = &Resolve;
        b.readRotation_ = &Read; b.writeRotation_ = &Write; b.writePosition_ = &Position;
        Snapshot s; s.count=2; s.generation=b.generation_.load(); s.inject=true; s.ticks=Ticks();
        s.poses[0].handle.index=0; s.poses[0].hid=0; s.poses[0].rotation={0,0,0,1}; s.poses[0].position={1,2,3};
        s.poses[1].handle.index=1; s.poses[1].hid=10; s.poses[1].rotation={0,1,0,0};
        TestStream stream; Diagnostic d;
        CHECK(b.NativePass(s,&stream,d) && d.writes==2 && d.injected && stream.rotations==2 && stream.positions==1);
        CHECK(d.before.w==1 && d.after.y==1 && stream.p[0].x==1);
        s.ancestorCount=2; s.intermediateAncestorCount=1;
        s.ancestors[0]={}; s.ancestors[0].handle.index=2; s.ancestors[0].handleValid=true; s.ancestors[0].sceneValid=true;
        s.ancestors[0].isActorRoot=false; s.ancestors[0].sceneLocalPos={4,5,6}; s.ancestors[0].sceneLocalRot={0,0,1,0};
        s.ancestors[1]={}; s.ancestors[1].handle.index=3; s.ancestors[1].handleValid=true; s.ancestors[1].sceneValid=true;
        s.ancestors[1].isActorRoot=true; s.ancestors[1].sceneLocalPos={9,9,9}; s.ancestors[1].sceneLocalRot={1,0,0,0};
        stream={}; d={};
        CHECK(b.NativePass(s,&stream,d) && d.writes==2 && d.injected && stream.rotations==3 && stream.positions==2);
        CHECK(stream.p[2].x==4 && stream.p[2].y==5 && stream.p[2].z==6 && stream.q[2].z==1);
        CHECK(stream.p[3].x==0 && stream.q[3].w==1);
        s.ancestorCount=0; s.intermediateAncestorCount=0;
        stream={}; stream.failResolve=true; d={};
        CHECK(!b.NativePass(s,&stream,d) && stream.rotations==0 && stream.positions==0);
        stream={}; stream.pointers[5]=0; d={}; CHECK(!b.NativePass(s,&stream,d) && stream.rotations==0);
        stream={}; b.fault_.store(true); d={}; CHECK(b.NativePass(s,&stream,d) && !d.injected && stream.rotations==0);
        b.fault_.store(false); ++s.generation; CHECK(!b.NativePass(s,&stream,d) && stream.rotations==0); --s.generation;
        alignas(16) unsigned char job[1024]{}; uintptr_t hair=123,arm=456;
        std::memcpy(job+profile::Hair,&hair,8); std::memcpy(job+profile::Arm,&arm,8);
        s.hair=hair; s.arm=arm; s.ticks=Ticks(); b.current_=s; stream={};
        CHECK(b.BeforeSwing(job+profile::Swing,&stream) && b.matches_.load()==1 && b.nativeTimer_.calls.load()==1);
        CHECK(stream.rotations==2 && b.diagnostic_.writes==2);
        {
            b.readWorldPosition_ = &ReadWorldPos; b.readWorldRotation_ = &ReadWorldRot;
            b.writeWorldPosition_ = &WriteWorldPos; b.writeWorldRotation_ = &WriteWorldRot;
            b.swingHipsHandleVerified_ = true;
            Handle rootH{2, 4, -1}, hipsRefH{2, 5, -1};
            uint8_t isStreamOne = 1, isStreamZero = 0;
            auto* swingPtr = job + profile::Swing;
            std::memcpy(swingPtr + profile::SwingRootHandle, &rootH, sizeof(Handle));
            std::memcpy(swingPtr + profile::SwingRootHandle + profile::ReadOnlyHandleIsStream, &isStreamOne, 1);
            std::memcpy(swingPtr + profile::SwingHipsHandle, &hipsRefH, sizeof(Handle));
            std::memcpy(swingPtr + profile::SwingHipsHandle + profile::ReadOnlyHandleIsStream, &isStreamOne, 1);
            stream = {}; stream.wp[0] = {1.5f, 0.88f, -6.6f}; stream.wp[4] = {10.0f, 0.5f, 20.0f};
            stream.wq[4] = {0, 1, 0, 0}; stream.wp[5] = {99.0f, 0.0f, 99.0f};
            b.current_.ticks = Ticks();
            CHECK(b.BeforeSwing(swingPtr, &stream));
            CHECK(stream.wp[5].x == 1.5f && stream.wp[5].y == 0.5f && stream.wp[5].z == -6.6f);
            CHECK(stream.wq[5].y == 1.0f && stream.wq[5].w == 0.0f);
            CHECK(stream.worldPositions == 1 && stream.worldRotations == 1 && b.diagnostic_.writes == 2);
            // Alias guard: never overwrite humanoid bone even if SwingHipsHandle shares its index.
            hipsRefH.index = 0;
            std::memcpy(swingPtr + profile::SwingHipsHandle, &hipsRefH, sizeof(Handle));
            stream = {}; stream.wp[0] = {1.5f, 0.88f, -6.6f}; stream.wp[4] = {10.0f, 0.5f, 20.0f};
            b.current_.ticks = Ticks();
            CHECK(b.BeforeSwing(swingPtr, &stream) && stream.worldPositions == 0 && stream.worldRotations == 0 && stream.wp[0].y == 0.88f);
            // Non-stream guard: skip without faulting when ReadOnlyTransformHandle is not a stream handle.
            hipsRefH.index = 5;
            std::memcpy(swingPtr + profile::SwingHipsHandle, &hipsRefH, sizeof(Handle));
            std::memcpy(swingPtr + profile::SwingHipsHandle + profile::ReadOnlyHandleIsStream, &isStreamZero, 1);
            stream = {}; b.current_.ticks = Ticks();
            CHECK(b.BeforeSwing(swingPtr, &stream) && stream.worldPositions == 0 && !b.fault_.load());
            b.swingHipsHandleVerified_ = false;
            b.readWorldPosition_ = nullptr; b.readWorldRotation_ = nullptr;
            b.writeWorldPosition_ = nullptr; b.writeWorldRotation_ = nullptr;
            std::memset(swingPtr, 0, 64);
        }
        {
            b.experimentReady_ = true; b.quartzVariant_ = &profile::QuartzVariants[0];
            b.burst_ = nullptr;
            b.current_.beforeQuartz = false; b.current_.inject = true;
            const auto matchesBefore = b.matches_.load();
            stream = {}; b.current_.ticks = Ticks();
            CHECK(b.PreQuartzSync(job, &stream, b.quartzVariant_->quartzReturn));
            CHECK(stream.rotations == 2 && stream.positions == 1);
            CHECK(b.matches_.load() == matchesBefore && !b.fault_.load());
            stream = {};
            CHECK(!b.PreQuartzSync(job, &stream, 1) && stream.rotations == 0 && !b.fault_.load());
            b.current_.beforeQuartz = true;
            CHECK(!b.PreQuartzSync(job, &stream, b.quartzVariant_->quartzReturn) && stream.rotations == 0);
            b.current_.beforeQuartz = false; b.current_.inject = false;
            CHECK(!b.PreQuartzSync(job, &stream, b.quartzVariant_->quartzReturn) && stream.rotations == 0);
            b.current_.inject = true; b.experimentReady_ = false;
            CHECK(!b.PreQuartzSync(job, &stream, b.quartzVariant_->quartzReturn) && stream.rotations == 0 && !b.fault_.load());
            b.quartzVariant_ = nullptr;
        }
        b.current_.noSceneForces=true; b.current_.ticks=Ticks();
        uint64_t filterGeneration{};
        CHECK(b.BeforeSwing(job+profile::Swing,&stream,0,s.generation,&filterGeneration) && filterGeneration==s.generation);
        std::array<unsigned char,profile::SwingPropertiesSize+2> properties;
        properties.fill(0x5a);
        b.FilterSceneForces(properties.data()+1,filterGeneration+1);
        CHECK(properties[1+profile::SwingSceneForceOffset]==0x5a && b.filteredForceGeneration_==0);
        b.FilterSceneForces(properties.data()+1,filterGeneration);
        for (size_t i=0; i<properties.size(); ++i) {
            const size_t first=1+profile::SwingSceneForceOffset;
            CHECK(properties[i]==(i>=first && i<first+profile::SwingSceneForceSize ? 0 : 0x5a));
        }
        b.State(GBB_STATE_INJECTING,GBB_OK,"Test");
        GbbStatus filtered{}; filtered.size=sizeof(filtered); filtered.version=GBB_API_VERSION;
        CHECK(b.Status(&filtered)==GBB_OK && std::strcmp(filtered.detail,"scene_forces_filtered")==0);
        b.ToggleSwingForceCapture();
        CHECK(b.swingForceCaptureOpen_ && b.swingForceCaptureRequested_.load());
        b.current_.frame=42;
        b.current_.time=2.5f;
        b.current_.ticks=Ticks();
        SwingProbePose probe;
        CHECK(b.BeforeSwing(job+profile::Swing,&stream,0,s.generation,&filterGeneration,&probe));
        CHECK(probe.head.frame==42 && probe.head.time==2.5f && probe.hipsTargetPosition.x==1.f);
        CHECK(probe.hipsBeforeValid && probe.hipsAfterValid && probe.hipsAfter.w==1.f);
        const float wind=0.4f;
        std::memcpy(properties.data()+1+profile::SwingSceneForceOffset+6*sizeof(float),&wind,sizeof(wind));
        b.FilterSceneForces(properties.data()+1,filterGeneration+1,&probe);
        CHECK(b.swingForceCapture_->count==0);
        b.FilterSceneForces(properties.data()+1,filterGeneration,&probe);
        CHECK(b.swingForceCapture_->count==1 && b.swingForceCapture_->samples[0].valid &&
              b.swingForceCapture_->samples[0].filtered && b.swingForceCapture_->samples[0].raw[6]==wind);
        CHECK(properties[1+profile::SwingSceneForceOffset+6*sizeof(float)]==0);
        std::string probeJson="[";
        b.AppendSwingForceSamples(probeJson,3);
        CHECK(probeJson.find("\"token\":3")!=std::string::npos &&
              probeJson.find("\"source_frame\":42")!=std::string::npos &&
              probeJson.find("\"filtered\":true")!=std::string::npos);
        b.swingForceCapture_->count=SwingForceCapture::Capacity;
        b.FilterSceneForces(properties.data()+1,filterGeneration,&probe);
        CHECK(b.swingForceCapture_->count==SwingForceCapture::Capacity && b.swingForceCapture_->dropped==1);
        b.swingForceCapture_->deadline=Ticks()-1;
        b.FilterSceneForces(properties.data()+1,filterGeneration,&probe);
        CHECK(!b.swingForceCaptureRequested_.load() && b.swingForceCapture_->dropped==1);
        b.ToggleSwingForceCapture();
        CHECK(!b.swingForceCaptureOpen_ && !b.swingForceCapture_);
        b.current_.noSceneForces=false;
        b.current_.ticks=Ticks()-b.frequency_.load(); stream={};
        CHECK(b.BeforeSwing(job+profile::Swing,&stream) && stream.rotations==0 && b.expired_.load()==1);
        b.current_.noSceneForces=true; filterGeneration=0;
        CHECK(b.BeforeSwing(job+profile::Swing,&stream,0,s.generation,&filterGeneration) && filterGeneration==s.generation && stream.rotations==0 && b.expired_.load()==2);
        b.fault_.store(true); filterGeneration=0;
        CHECK(b.BeforeSwing(job+profile::Swing,&stream,0,s.generation,&filterGeneration) && filterGeneration==0);
        b.fault_.store(false); b.current_.noSceneForces=false;
        b.current_.arm=999; CHECK(!b.BeforeSwing(job+profile::Swing,&stream) && b.identitySkips_.load()==1);
        b.current_=s; b.current_.ticks=Ticks(); stream={}; stream.failResolve=true;
        CHECK(b.BeforeSwing(job+profile::Swing,&stream) && b.fault_.load() && b.failures_.load()==1);
        const auto generation=b.generation_.load(); b.Cancel(false);
        CHECK(b.current_.count==0 && b.generation_.load()>generation && b.fault_.load());
        b.Cancel(true); CHECK(!b.fault_.load());
        b.burst_=reinterpret_cast<HMODULE>(job); b.burstSize_=sizeof(job);
        const auto caller=reinterpret_cast<uintptr_t>(job+8);
        b.CaptureTrace(caller,.01f); b.CaptureTrace(caller,.02f); b.CaptureTrace(caller,.005f);
        CHECK(b.traces_[0].calls==3 && b.traces_[0].caller==8 && b.traces_[0].first==.01f &&
              b.traces_[0].minimum==.005f && b.traces_[0].maximum==.02f);
        for(int i=1;i<33;++i) b.CaptureTrace(caller+i,.01f);
        CHECK(b.traces_[31].calls==1 && b.droppedTraces_.load()==1);
        b.CaptureTrace(reinterpret_cast<uintptr_t>(job)-1,.01f);
        CHECK(b.droppedTraces_.load()==1); // Other modules do not consume slots.
        b.Cancel(true); CHECK(b.traces_[0].calls==3); // Evidence survives Clear.
        b.mainThread_.store(GetCurrentThreadId());
        int logged{};
        GbbConfig config{}; config.size=sizeof(config); config.version=GBB_API_VERSION;
        config.log=&LogCount; config.log_context=&logged;
        CHECK(b.Configure(&config)==GBB_OK);
        b.State(GBB_STATE_READY,GBB_OK,"Test callback before shutdown"); CHECK(logged==1);
        s.generation=b.generation_.load(); s.ticks=Ticks(); b.current_=s;
        const auto beforeShutdown=b.generation_.load(), matches=b.matches_.load(), failed=b.failures_.load();
        int shutdownResult{};
        std::thread shutdown([&]{ shutdownResult=b.Shutdown(); }); shutdown.join();
        CHECK(shutdownResult==GBB_OK && b.stopped_.load() && !b.observing_.load());
        CHECK(b.current_.count==0 && b.generation_.load()>beforeShutdown && b.log_==nullptr && b.logContext_==nullptr);
        CHECK(logged==1 && b.state_==GBB_STATE_SHUTDOWN && b.result_==GBB_E_SHUTDOWN);
        b.State(GBB_STATE_INJECTING,GBB_OK,"Stale main-thread result");
        CHECK(logged==1 && b.state_==GBB_STATE_SHUTDOWN);
        stream={}; d={}; CHECK(!b.NativePass(s,&stream,d) && stream.rotations==0);
        CHECK(!b.BeforeSwing(job+profile::Swing,&stream) && stream.rotations==0);
        CHECK(b.matches_.load()==matches && b.failures_.load()==failed);
        b.originalSwing_=&SolverCount;
        int solverCalls{}; const auto swingCalls=b.swingCalls_.load(), probeCalls=b.probeCalls_.load();
        Bridge::SwingDetour(nullptr,&solverCalls); CHECK(solverCalls==1 && b.swingCalls_.load()==swingCalls);
        CHECK(Bridge::DeltaDetour(nullptr)==1.0f/120.0f && b.probeCalls_.load()==probeCalls);
        const auto stoppedGeneration=b.generation_.load();
        CHECK(b.Shutdown()==GBB_OK && b.generation_.load()==stoppedGeneration);
        CHECK(b.Configure(&config)==GBB_E_SHUTDOWN && b.Clear(0)==GBB_E_SHUTDOWN && b.Publish(nullptr)==GBB_E_SHUTDOWN);
        // Stop while a worker pass holds a copied snapshot. Shutdown must not
        // allow the old pass to publish a failure/fault or start stream writes.
        Bridge racing; racing.Clock(); racing.originalDelta_=&Delta; racing.resolve_=&ResolveAndCancel;
        racing.readRotation_=&Read; racing.writeRotation_=&Write; racing.writePosition_=&Position;
        s.generation=racing.generation_.load(); s.ticks=Ticks(); racing.current_=s;
        cancelDuringResolve=&racing; stream={};
        CHECK(racing.BeforeSwing(job+profile::Swing,&stream));
        CHECK(racing.stopped_.load() && racing.state_==GBB_STATE_SHUTDOWN && stream.rotations==0);
        CHECK(racing.matches_.load()==0 && racing.failures_.load()==0 && !racing.fault_.load() && racing.diagnostic_.sequence==0);
        // Rejected initialization still permits bounded explicit metadata
        // export. Raw boxed offsets remain evidence and the header assumption
        // must not be promoted into an independently observed value.
        racing.metadataLoaded_=true; racing.failedInitialization_=true;
        auto& meta=racing.meta_;
        meta.domainGet=&MetadataDomain; meta.assemblyOpen=&MetadataAssembly; meta.assemblyImage=&MetadataImage;
        meta.classFind=&MetadataClass; meta.valueSize=&MetadataSize; meta.classFields=&MetadataFields;
        meta.fieldName=&MetadataName; meta.fieldOffset=&MetadataOffset; meta.fieldFlags=&MetadataFlags;
        meta.fieldType=&MetadataType; meta.typeCode=&MetadataTypeCode;
        metadataFields[0]={"m_AnimatorBindingsVersion",16};
        metadataFields[1]={"handleIndex",20}; metadataFields[2]={"skeletonIndex",24};
        metadataFields[3]={"Static\\\"\nField",0,0x10}; metadataCount=4;
        std::string abiReport; racing.AppendAbiReport(abiReport);
        CHECK(abiReport.find("\"metadata_report_available\": true")!=std::string::npos);
        CHECK(abiReport.find("\"handle_value_size\":12")!=std::string::npos);
        CHECK(abiReport.find("\"handle_fields_unboxed\":{\"m_AnimatorBindingsVersion\":0,\"handleIndex\":4,\"skeletonIndex\":8}")!=std::string::npos);
        CHECK(abiReport.find("\"raw_boxed_offset\":20")!=std::string::npos);
        CHECK(abiReport.find("Static\\\\\\\"\\u000aField")!=std::string::npos);
        CHECK(abiReport.find("\"fields_truncated\":false")!=std::string::npos);
        CHECK(abiReport.find("\"observed\": {\"pointer_size\":8,\"boxed_header_size\"")==std::string::npos);
        for(int i=4;i<65;++i) metadataFields[i]={"Extra",28}; metadataCount=65;
        abiReport.clear(); racing.AppendAbiReport(abiReport);
        CHECK(abiReport.find("\"fields_truncated\":true")!=std::string::npos);
        CHECK(racing.state_==GBB_STATE_SHUTDOWN && racing.failedInitialization_ && !racing.initialized_);
        selfReset();
        StructuralQuartzGate();
    }
    // Structural Quartz picks the wrapper observed for a bound actor job and
    // refuses before the first observation or after two different wrappers.
    static void StructuralQuartzGate() {
        Bridge q(false);
        auto* image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        CHECK(image);
        q.burst_=reinterpret_cast<HMODULE>(image);
        const auto base=reinterpret_cast<uintptr_t>(image);
        q.swingCandidates_.values[0]={0x100,0x140,0x800,0x220,0x200,0x260,0,0,0};
        q.swingCandidates_.values[1]={0x100,0x140,0x800,0x320,0x300,0x360,0x400,0x480,0x310,1};
        q.swingCandidates_.count=2;
        CHECK(!q.QuartzPending());
        q.discoveredSwingEntry_=0x100;
        CHECK(q.QuartzPending() && !q.EnableQuartzExperiment());
        CHECK(!std::strcmp(q.quartzStatus_.load(),"quartz_awaiting_swing_wrapper") && !q.quartzVariant_);
        q.ObserveWrapper(base+0x220);
        CHECK(!q.QuartzPending() && !q.EnableQuartzExperiment());
        CHECK(!std::strcmp(q.quartzStatus_.load(),"quartz_wrapper_unverified") && !q.quartzVariant_);
        q.ObserveWrapper(base+0x220);
        CHECK(q.observedWrapper_.load()==base+0x220);
        q.ObserveWrapper(base+0x320);
        CHECK(q.observedWrapper_.load()==Bridge::AmbiguousWrapper && !q.EnableQuartzExperiment());
        CHECK(!std::strcmp(q.quartzStatus_.load(),"quartz_wrapper_ambiguous") && !q.quartzVariant_);
        q.ObserveWrapper(base+0x320);
        CHECK(q.observedWrapper_.load()==Bridge::AmbiguousWrapper);
        const auto* site=q.swingCandidates_.Wrapper(0x100,base,base+0x320);
        CHECK(site && !q.swingCandidates_.Wrapper(0x101,base,base+0x320));
        const auto derived=profile::DeriveQuartz(*site);
        CHECK(derived.swing==0x100 && derived.wrapper==0x300 && derived.wrapperEnd==0x360 && derived.quartz==0x400 &&
              derived.quartzEnd==0x480 && derived.quartzReturn==0x310 && derived.swingReturn==0x320);
        CHECK(!std::memcmp(derived.quartzArgs,profile::QuartzVariants[1].quartzArgs,sizeof(derived.quartzArgs)));
        CHECK(VirtualFree(image,0,MEM_RELEASE));
        selfReset();
    }
    static void selfReset() { Bridge::self_=&instance; }
};
}
static void TestProfile() {
    using namespace gbb;
    auto* bytes=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x200000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE)); CHECK(bytes);
    auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(bytes); dos->e_magic=IMAGE_DOS_SIGNATURE; dos->e_lfanew=0x80;
    auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes+0x80); nt->Signature=IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine=IMAGE_FILE_MACHINE_AMD64; nt->OptionalHeader.Magic=IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt->OptionalHeader.SizeOfImage=0x200000;
    bytes[0x160000]=1; // valid minimal UNWIND_INFO
    RUNTIME_FUNCTION functions[2]{};
    for(int i=0;i<2;++i) {
        const auto& v=profile::Variants[i]; functions[i]={v.begin,v.end,0x160000};
        std::memcpy(bytes+v.begin,profile::Entry,sizeof(profile::Entry));
        bytes[v.returned-6]=0xff; bytes[v.returned-5]=0x15;
        int32_t displacement=profile::DeltaSlot-v.returned; std::memcpy(bytes+v.returned-4,&displacement,4);
    }
    void* target=reinterpret_cast<void*>(&gbb::Delta); std::memcpy(bytes+profile::DeltaSlot,&target,8);
    CHECK(RtlAddFunctionTable(functions,2,reinterpret_cast<DWORD64>(bytes)));
    for(const auto& v:profile::Variants) {
        auto caller=reinterpret_cast<uintptr_t>(bytes+v.returned);
        CHECK(profile::VerifyCaller(caller,reinterpret_cast<HMODULE>(bytes),target)==reinterpret_cast<uintptr_t>(bytes+v.begin));
        bytes[v.begin]=0x90; CHECK(!profile::VerifyCaller(caller,reinterpret_cast<HMODULE>(bytes),target)); bytes[v.begin]=profile::Entry[0];
        CHECK(!profile::VerifyCaller(caller+1,reinterpret_cast<HMODULE>(bytes),target));
        CHECK(!profile::VerifyCaller(caller,reinterpret_cast<HMODULE>(bytes),reinterpret_cast<void*>(1)));
    }
    nt->FileHeader.Machine=IMAGE_FILE_MACHINE_I386;
    CHECK(!profile::VerifyCaller(reinterpret_cast<uintptr_t>(bytes+profile::Variants[0].returned),reinterpret_cast<HMODULE>(bytes),target));
    CHECK(RtlDeleteFunctionTable(functions)); CHECK(VirtualFree(bytes,0,MEM_RELEASE));
}
static void TestSwingDiscovery() {
    using namespace gbb;
    constexpr uint32_t imageSize = 0x4000, unwind = 0x3000, slot = 0x3020;
    constexpr uint32_t swing = 0x1100, quartz = 0x1400, wrapper = 0x1500, duplicate = 0x1700;
    constexpr uint32_t deltaCall = swing + 0x64;
    constexpr int32_t swingOffset = 0xf0, timeOffset = 0x238;
    auto* bytes = static_cast<unsigned char*>(VirtualAlloc(nullptr, imageSize, MEM_RESERVE|MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(bytes);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(bytes);
    dos->e_magic = IMAGE_DOS_SIGNATURE; dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 2;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt->OptionalHeader.SizeOfImage = imageSize;
    nt->OptionalHeader.SizeOfHeaders = 0x400;
    auto* sections = IMAGE_FIRST_SECTION(nt);
    sections[0].VirtualAddress = 0x1000; sections[0].Misc.VirtualSize = 0x1000;
    sections[0].Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE;
    sections[1].VirtualAddress = 0x3000; sections[1].Misc.VirtualSize = 0x1000;
    sections[1].Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;

    bytes[unwind] = 1;
    RUNTIME_FUNCTION functions[] = {
        {swing, swing + 0x200, unwind}, {quartz, quartz + 0x50, unwind},
        {wrapper, wrapper + 0x100, unwind}, {duplicate, duplicate + 0x100, unwind}
    };
    const auto base = reinterpret_cast<DWORD64>(bytes);
    CHECK(RtlAddFunctionTable(functions, static_cast<DWORD>(std::size(functions)), base));
    const auto module = reinterpret_cast<HMODULE>(bytes);
    const auto delta = reinterpret_cast<void*>(&gbb::Delta);
    std::memcpy(bytes + slot, &delta, sizeof(delta));
    auto copy = [&](uint32_t at, std::initializer_list<unsigned char> op) {
        std::memcpy(bytes + at, op.begin(), op.size());
    };
    auto relativeTarget = [&](uint32_t returned, uint32_t target) {
        const int32_t displacement = static_cast<int32_t>(target) - static_cast<int32_t>(returned);
        std::memcpy(bytes + returned - 4, &displacement, sizeof(displacement));
    };
    auto writeWrapper = [&](uint32_t entry, const profile::QuartzVariant& form) {
        const auto quartzArgs = entry + 0x30;
        std::memcpy(bytes + quartzArgs, form.quartzArgs, form.quartzArgsSize);
        bytes[quartzArgs + form.quartzArgsSize] = 0xe8;
        relativeTarget(quartzArgs + form.quartzArgsSize + 5, quartz);
        const auto swingArgs = entry + 0x68;
        std::memcpy(bytes + swingArgs, form.swingArgs, form.swingArgsSize);
        std::memcpy(bytes + swingArgs + 3, &swingOffset, sizeof(swingOffset));
        bytes[swingArgs + form.swingArgsSize] = 0xe8;
        const auto returned = swingArgs + form.swingArgsSize + 5;
        relativeTarget(returned, swing);
        return returned;
    };

    for (unsigned cpu = 0; cpu < 2; ++cpu) {
        const auto& form = profile::QuartzVariants[cpu];
        std::memset(bytes + 0x1000, 0x90, 0x1000);
        std::memcpy(bytes + swing, profile::Entry, sizeof(profile::Entry));
        bytes[swing + 11] = 0x58; // A different stack reservation.
        std::memcpy(bytes + quartz, form.prefix, 12);
        const auto wrapperReturn = writeWrapper(wrapper, form);
        copy(swing + 0x20, {0x48, 0x89, 0xcf}); // mov rdi, rcx
        copy(deltaCall, {0xff, 0x15});
        relativeTarget(deltaCall + 6, slot);
        const auto load = swing + 0x40;
        const auto add = deltaCall + 6;
        const auto store = add + 0x20;
        if (cpu == 0) {
            copy(load, {0xf3, 0x0f, 0x10, 0xb7}); // movss xmm6, [rdi+clock]
            copy(add, {0xf3, 0x0f, 0x58, 0xc6}); // addss xmm0, xmm6
            copy(store, {0xf3, 0x0f, 0x11, 0x87}); // movss [rdi+clock], xmm0
        } else {
            copy(load, {0xc5, 0xfa, 0x10, 0xb7}); // vmovss xmm6, [rdi+clock]
            copy(add, {0xc5, 0xca, 0x58, 0xc0}); // vaddss xmm0, xmm6, xmm0
            copy(store, {0xc5, 0xfa, 0x11, 0x87}); // vmovss [rdi+clock], xmm0
        }
        std::memcpy(bytes + load + 4, &timeOffset, sizeof(timeOffset));
        std::memcpy(bytes + store + 4, &timeOffset, sizeof(timeOffset));
        const auto found = profile::ScanSwing(module, swingOffset, timeOffset);
        CHECK(found.count == 1);
        const auto& candidate = found.values[0];
        CHECK(candidate.entry == swing && candidate.wrapperReturn == wrapperReturn && candidate.deltaSlot == slot);
        CHECK(candidate.wrapper == wrapper && candidate.wrapperEnd == wrapper + 0x100 && candidate.form == cpu);
        CHECK(candidate.quartz == quartz && candidate.quartzEnd == quartz + 0x50 &&
              candidate.quartzReturn == wrapper + 0x30 + form.quartzArgsSize + 5);
        CHECK(profile::ObservedDelta(module, candidate, base + deltaCall + 6, delta));
        CHECK(!profile::ObservedDelta(module, candidate, base + deltaCall + 7, delta));
        CHECK(!profile::ObservedDelta(module, candidate, base + deltaCall + 6, bytes));
        CHECK(!profile::ScanSwing(module, swingOffset, profile::SwingTime).count);
        CHECK(!profile::ScanSwing(module, profile::Swing, timeOffset).count);

        bytes[add + 2] ^= 1;
        CHECK(!profile::ScanSwing(module, swingOffset, timeOffset).count);
        bytes[add + 2] ^= 1;
        sections[1].Characteristics |= IMAGE_SCN_MEM_EXECUTE;
        CHECK(!profile::ScanSwing(module, swingOffset, timeOffset).count);
        sections[1].Characteristics &= ~IMAGE_SCN_MEM_EXECUTE;
        if (cpu == 1) {
            const auto duplicateReturn = writeWrapper(duplicate, form);
            const auto shared = profile::ScanSwing(module, swingOffset, timeOffset);
            CHECK(shared.count == 2);
            CHECK(shared.values[0].wrapperReturn == wrapperReturn && shared.values[1].wrapperReturn == duplicateReturn);
            for (unsigned i = 0; i < shared.count; ++i) {
                const auto& site = shared.values[i];
                CHECK(site.entry == swing && site.deltaReturn == deltaCall + 6 && site.deltaSlot == slot);
                CHECK(profile::ObservedDelta(module, site, base + deltaCall + 6, delta));
            }
            CHECK(!profile::VerifyCaller(base + deltaCall + 6, module, delta));
            CHECK(shared.AllowsWrapper(swing, base, base + wrapperReturn));
            CHECK(shared.AllowsWrapper(swing, base, base + duplicateReturn));
            CHECK(!shared.AllowsWrapper(swing, base, base + duplicateReturn + 1));
            CHECK(!shared.AllowsWrapper(swing + 1, base, base + duplicateReturn));

            auto conflicts = shared;
            CHECK(!conflicts.Add(shared.values[1]));
            CHECK(!conflicts.Add({swing, deltaCall + 7, slot, duplicateReturn + 1}));
            CHECK(!conflicts.Add({swing, deltaCall + 6, slot + 8, duplicateReturn + 1}));
            CHECK(!conflicts.Add({swing + 1, deltaCall + 6, slot, duplicateReturn + 1}));
        }
    }
    CHECK(RtlDeleteFunctionTable(functions)); CHECK(VirtualFree(bytes, 0, MEM_RELEASE));
}
static void TestSceneForceReaderProfile() {
    using namespace gbb;
    auto* bytes=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    CHECK(bytes);
    const auto base=reinterpret_cast<uintptr_t>(bytes);
    bytes[0x800]=1; // valid minimal UNWIND_INFO
    auto v=profile::SwingPropertyReaders[0];
    v.reader=0x100; v.end=0x110; v.callReturn=0x220;
    RUNTIME_FUNCTION function{v.reader,v.end,0x800};
    CHECK(RtlAddFunctionTable(&function,1,base));
    std::memset(bytes+v.reader,0x90,v.end-v.reader);
    v.fingerprint=14695981039346656037ull;
    for (uint32_t i=v.reader; i<v.end; ++i) v.fingerprint=(v.fingerprint^bytes[i])*1099511628211ull;
    const auto args=v.callReturn-5-sizeof(v.callArguments);
    std::memcpy(bytes+args,v.callArguments,sizeof(v.callArguments));
    bytes[v.callReturn-5]=0xe8;
    const int32_t displacement=static_cast<int32_t>(v.reader)-static_cast<int32_t>(v.callReturn);
    std::memcpy(bytes+v.callReturn-4,&displacement,sizeof(displacement));
    CHECK(profile::MatchesSwingPropertyReader(base,0x1000,v));
    CHECK(!profile::MatchesSwingPropertyReader(base,0x200,v));
    bytes[args]^=1; CHECK(!profile::MatchesSwingPropertyReader(base,0x1000,v)); bytes[args]^=1;
    bytes[v.callReturn-4]^=1; CHECK(!profile::MatchesSwingPropertyReader(base,0x1000,v)); bytes[v.callReturn-4]^=1;
    bytes[v.end-1]^=1; CHECK(!profile::MatchesSwingPropertyReader(base,0x1000,v)); bytes[v.end-1]^=1;
    ++v.end; CHECK(!profile::MatchesSwingPropertyReader(base,0x1000,v));
    CHECK(RtlDeleteFunctionTable(&function)); CHECK(VirtualFree(bytes,0,MEM_RELEASE));
}
// A synthetic Swing body calls (table, output, stream) and a reader that
// saves the output, writes globalForce and the trailing count, and returns it.
static void TestPropertyReaderDiscovery() {
    using namespace gbb;
    constexpr uint32_t swing = 0x1100, deltaReturn = swing + 0x40, reader = 0x1400, other = 0x1600, unwind = 0x3000;
    auto* bytes = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x4000, MEM_RESERVE|MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(bytes);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(bytes);
    dos->e_magic = IMAGE_DOS_SIGNATURE; dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE; nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 1; nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt->OptionalHeader.SizeOfImage = 0x4000;
    nt->OptionalHeader.SizeOfHeaders = 0x400;
    auto* section = IMAGE_FIRST_SECTION(nt);
    section->VirtualAddress = 0x1000; section->Misc.VirtualSize = 0x1000;
    section->Characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE;
    bytes[unwind] = 1;
    RUNTIME_FUNCTION functions[] = {{swing, swing + 0x200, unwind}, {reader, reader + 0x100, unwind}, {other, other + 0x100, unwind}};
    const auto base = reinterpret_cast<DWORD64>(bytes);
    CHECK(RtlAddFunctionTable(functions, static_cast<DWORD>(std::size(functions)), base));
    const auto module = reinterpret_cast<HMODULE>(bytes);
    auto copy = [&](uint32_t at, std::initializer_list<unsigned char> op) { std::memcpy(bytes + at, op.begin(), op.size()); };
    auto call = [&](uint32_t at, uint32_t target, bool avx) {
        copy(at, {0x48,0x8d,0x4d,0xb8, 0x48,0x8d,0x95,0x8c,0,0,0, 0x4c,0x8d,0x85,0xe0,1,0,0}); // lea rcx/rdx/r8, [rbp+...]
        uint32_t next = at + 18;
        if (avx) { copy(next, {0xc5,0xf8,0x77}); next += 3; }
        bytes[next] = 0xe8;
        const int32_t displacement = static_cast<int32_t>(target) - static_cast<int32_t>(next + 5);
        std::memcpy(bytes + next + 1, &displacement, sizeof(displacement));
        return next + 5;
    };
    auto body = [&](uint32_t at, bool avx) {
        std::memset(bytes + at, 0x90, 0x100);
        copy(at + 0x10, {0x48,0x89,0xd6}); // mov rsi, rdx
        if (avx) copy(at + 0x40, {0xc5,0xfa,0x11,0x46,0x20}); // vmovss [rsi+0x20], xmm0
        else copy(at + 0x40, {0xf3,0x0f,0x11,0x46,0x20}); // movss [rsi+0x20], xmm0
        copy(at + 0x60, {0x89,0x46,0x64, 0x48,0x89,0xf0}); // mov [rsi+0x64], eax; mov rax, rsi
        bytes[at + 0x80] = 0xc3;
    };
    for (int avx = 0; avx < 2; ++avx) {
        std::memset(bytes + 0x1000, 0x90, 0x1000);
        body(reader, avx); body(other, avx);
        bytes[other + 0x62] = 0x60; // Writes a different trailing field.
        const profile::SwingCandidate site{swing, deltaReturn, 0, 0};
        const auto returned = call(swing + 0x80, reader, avx);
        const auto found = profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset);
        CHECK(found.reader == reader && found.end == reader + 0x100 && found.callReturn == returned);
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize + 4, profile::SwingSceneForceOffset).reader);
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset + 4).reader);
        CHECK(!profile::FindPropertyReader(module, {swing, returned, 0, 0}, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader);
        bytes[reader + 0x12] = 0xd0; // mov rax, rdx: output not kept in a saved register.
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader);
        bytes[reader + 0x12] = 0xd6;
        bytes[reader + 0x65] = 0xd8; // Returns a different register.
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader);
        bytes[reader + 0x65] = 0xf0;
        bytes[swing + 0x80 + 13] = 0x05; // r8 becomes RIP-relative.
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader);
        bytes[swing + 0x80 + 13] = 0x85;
        call(swing + 0x100, other, avx); // A non-matching helper does not compete.
        CHECK(profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader == reader);
        call(swing + 0x140, reader, avx); // Two matching calls are ambiguous.
        CHECK(!profile::FindPropertyReader(module, site, profile::SwingPropertiesSize, profile::SwingSceneForceOffset).reader);
    }
    CHECK(RtlDeleteFunctionTable(functions)); CHECK(VirtualFree(bytes, 0, MEM_RELEASE));
}
int main() {
    gbb::BridgeTestAccess::Run(); TestProfile(); TestSwingDiscovery(); TestSceneForceReaderProfile(); TestPropertyReaderDiscovery();
    std::puts("Core tests: stream/write gates, scoped scene-force bounds, SSE/AVX PE/unwind guards and any-thread shutdown passed.");
    return 0;
}
