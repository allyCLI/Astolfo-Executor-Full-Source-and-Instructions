// Source: RobloxPlayerBeta.dll version-52ce6b53b208434f (0.751.0.7511605)
#pragma once
#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct lua_State;

#define REBASE(Address)                                                                                                \
    ((Address) == 0 ? uintptr_t{0} : ((Address) + reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr))))

typedef enum
{
    SUCCESS,
    YIELD,
    ERR
} CoroutineResult;

namespace RBX
{
struct LiveThreadRef
{
    int _Refs;
    char Pad0[0x24];
    lua_State* thread;
    int32_t thread_ref;
    int32_t objectId;
};

struct debugger_result_t
{
    std::int32_t result;
    std::int32_t unk[0x4];
};
} // namespace RBX

namespace ClientOffsets
{
    const uintptr_t Print                                = REBASE(0x1DA7CB0);
    const uintptr_t RawScheduler                         = REBASE(0x939D9D8);
    const uintptr_t OpcodeLookupTable                    = REBASE(0x77E8920);
    const uintptr_t AppdataInfoState                     = 0x380;
    // Unused in this build; value from NewOffsets.h is not a valid descriptor.
    const uintptr_t AppdataInfo                          = 0;
    const uintptr_t SingleSurfaceApp                     = 0;
    const uintptr_t LuaVMLoad                            = REBASE(0x200D800);
    const uintptr_t FireMouseClick                       = REBASE(0x4730E40);
    const uintptr_t FireRightMouseClick                  = REBASE(0x4730FE0);
    const uintptr_t FireMouseHoverEnter                  = REBASE(0x47323B0);
    const uintptr_t FireMouseHoverLeave                  = REBASE(0x4732550);
    const uintptr_t FireTouchInterest                    = REBASE(0x155F570);
    const uintptr_t FireProximityPrompt                  = REBASE(0x3B5C370);
    const uintptr_t TaskDefer                            = REBASE(0x21AC4F0);
    const uintptr_t ScriptContextResume                  = REBASE(0x20EA700);
    const uintptr_t GetScriptVMState                     = REBASE(0x2019230);
    const uintptr_t CastArgs                             = REBASE(0x1F67800);

    namespace InstanceBridge {
        const uintptr_t Push                             = REBASE(0x1FFDBF0);
    }
    namespace Instances {
        const uintptr_t PushInstance                     = REBASE(0x1FFDBF0);
        const uintptr_t PushInstanceObject               = REBASE(0x1FFDC80);
    }

    namespace RobloxProperty {
        const uintptr_t GetProperty                      = REBASE(0x1DEB430);
        const uintptr_t GetPropertyData                  = REBASE(0x1DEE5D0);
        const uintptr_t KTable                           = REBASE(0x8A62A40);
        const uintptr_t NameManagerPtr                   = REBASE(0x8AFB408);
        const uintptr_t InternPropertyName               = REBASE(0x34F6B90);
        const uintptr_t LookupPropertyName               = REBASE(0x34F6FA0);
        const uintptr_t OperatorDelete                   = REBASE(0x4F938F0);
        constexpr uintptr_t PropertyMapOffset            = 0x1E8;
        constexpr uintptr_t NameId                       = 0x20;
        constexpr uint32_t MaxNameId                     = 0x4000;
    }

    namespace MemberKind {
        constexpr uint32_t Property                      = 0;
        constexpr uint32_t Callback                      = 4;
    }

    namespace MemberMap {
        constexpr uintptr_t Capacity                     = 0x1EC;
        constexpr uintptr_t Mask                         = 0x1F0;
    }

    namespace CallbackDesc {
        constexpr uintptr_t IsAsync                      = 0x80;
        constexpr uintptr_t InstanceOffset               = 0x88;
    }

    namespace CallbackChain {
        constexpr uintptr_t HolderObject                 = 0x0;
        constexpr uintptr_t CaptureObject                = 0x10;
        constexpr uintptr_t CaptureContext               = 0x0;
        constexpr uintptr_t ContextLiveRef               = 0x10;
        constexpr uintptr_t FunctionImpl                 = 0x18;
        constexpr uintptr_t LambdaLiveRef                = 0x10;
        constexpr uintptr_t LiveRefAlive                 = 0x10;
        constexpr uintptr_t LiveRefThread                = 0x28;
        constexpr uintptr_t LiveRefValueRef              = 0x34;
    }

    namespace RobloxThread {
        const uintptr_t IdentityPtr                      = REBASE(0x8A92708);
        const uintptr_t GetTlsPointer                    = REBASE(0x8840);
        const uintptr_t GetCapabilities                  = REBASE(0x1DED0C0);
        constexpr uintptr_t IdentityStructIdentity       = 0x0;
        constexpr uintptr_t IdentityStructFlags          = 0x20;
        constexpr uintptr_t IdentityStructCapabilities   = 0x28;
        constexpr uintptr_t IdentityStructCapabilityResolver = 0x30;
    }
    namespace Identity {
        const uintptr_t IdentityPointer                  = REBASE(0x8A92708);
        const uintptr_t GetTlsPointer                    = REBASE(0x8840);
        const uintptr_t GetCapabilities                  = REBASE(0x1DED0C0);
        constexpr uintptr_t TlsIdentity                  = 0x0;
        constexpr uintptr_t TlsFlags                     = 0x20;
        constexpr uintptr_t TlsCapabilities              = 0x28;
        constexpr uintptr_t TlsEngineCapabilities        = TlsCapabilities;
        constexpr uintptr_t TlsCapabilityResolver        = 0x30;
        constexpr uintptr_t TlsRecompute                 = TlsCapabilityResolver;
        constexpr uintptr_t ExtraSpaceShared             = 0x18;
        constexpr uintptr_t ExtraSpaceIdentity           = 0x58;
        constexpr uintptr_t ExtraSpaceCapabilities       = 0x80;
        constexpr uintptr_t SharedScriptContext          = 0x18;
        constexpr uintptr_t ExtraSpaceSourcePtr          = 0x90;
    }
    namespace GlobalState {
        constexpr uintptr_t Base                         = 0x438;
        constexpr uintptr_t Stride                       = 0x320;
        constexpr int Count                              = 2;
        constexpr uintptr_t Field                        = 0;
        constexpr int Transform                          = 3;
    }

    namespace Flags {
        const uintptr_t LockViolationInstanceCrash       = REBASE(0x870BDC0);
        const uintptr_t LockViolationScriptCrash         = REBASE(0x86BE290);
        const uintptr_t TaskSchedulerTargetFps           = REBASE(0x86DBE68);
        const uintptr_t S2PhysicsSenderRate              = REBASE(0x86BC840);
        const uintptr_t FallHeightToggle                 = REBASE(0x86EBB88);
        const uintptr_t UseRbxTransportClient            = REBASE(0x86F2578);
        const uintptr_t RakNetFallbackToRbxTransport     = REBASE(0x871E838);
        // FastFlags hash registry (52ce6b53b208434f): [Registry] -> registry object.
        const uintptr_t Registry                         = REBASE(0x8B03AD8);
        // Descriptor vtables (FLog::ValueGetSet specialisations).
        const uintptr_t UnregisteredVftable              = REBASE(0x7679F28);
        const uintptr_t ValueGetSetIntVftable            = REBASE(0x7679878);
        const uintptr_t ValueGetSetFIntVftable           = REBASE(0x7679990);
        const uintptr_t ValueGetSetFFlagVftable          = REBASE(0x7679AA8);
        const uintptr_t ValueGetSetBoolVftable           = REBASE(0x7679BC0);
        const uintptr_t ValueGetSetStringVftable         = REBASE(0x7679CD8);
        const uintptr_t ValueGetSetChannelVftable        = REBASE(0x7679E10);
        namespace Reg {
            constexpr uintptr_t Sentinel      = 0x8;
            constexpr uintptr_t Count         = 0x10;
            constexpr uintptr_t Buckets       = 0x18;
            constexpr uintptr_t Mask          = 0x30;
            constexpr uintptr_t NodePrev      = 0x0;
            constexpr uintptr_t NodeNext      = 0x8;
            constexpr uintptr_t NodeKey       = 0x10;
            constexpr uintptr_t NodeKeySize   = 0x20;
            constexpr uintptr_t NodeKeyCap    = 0x28;
            constexpr uintptr_t NodeDescriptor = 0x30;
            constexpr size_t    MaxFlags      = 65536;
        }
    }
    namespace FastFlags {
        const uintptr_t Registry              = REBASE(0x8B03AD8);
        constexpr uintptr_t RegistryEnd       = 0x8;
        constexpr uintptr_t RegistryCount     = 0x10;
        constexpr uintptr_t RegistryBuckets   = 0x18;
        constexpr uintptr_t RegistryMask      = 0x30;
        constexpr uintptr_t NodePrev          = 0x0;
        constexpr uintptr_t NodeNext          = 0x8;
        constexpr uintptr_t NodeKey           = 0x10;
        constexpr uintptr_t NodeKeySize       = 0x20;
        constexpr uintptr_t NodeKeyCapacity   = 0x28;
        constexpr uintptr_t NodeDescriptor    = 0x30;
        constexpr uintptr_t BucketStride      = 0x10;
        constexpr uintptr_t BucketTail        = 0x0;
        constexpr uintptr_t BucketHead        = 0x8;
        constexpr uintptr_t DescriptorVftable = 0x0;
        constexpr uintptr_t DescriptorSource  = 0x10;
        constexpr uintptr_t DescriptorType    = 0x14;
        constexpr uintptr_t DescriptorLocked  = 0x18;
        constexpr uintptr_t DescriptorStorage = 0x20;
        constexpr uintptr_t DescriptorDefault = 0x28;
        constexpr uintptr_t UnregisteredValue = 0x20;
        constexpr uintptr_t UnregisteredClone = 0x40;
        constexpr uintptr_t UnregisteredSet   = 0x60;
        constexpr uintptr_t GetterSlot        = 12;
        constexpr uintptr_t SetterSlot        = 4;
        constexpr uint32_t OverrideSource     = 0x7F;
        constexpr uint32_t DescriptorTypeChannel = 1;
        constexpr uint32_t DescriptorTypeString  = 2;
        constexpr uint32_t DescriptorTypeInt     = 3;
        constexpr uint32_t DescriptorTypeBool    = 4;
    }

    namespace Bytecode {
        constexpr unsigned OpcodeWireMultiplier          = 227;
    }

    namespace Luau {
        const uintptr_t Luau_Execute                     = REBASE(0x24F7F30);
        const uintptr_t LuaO_NilObject                   = REBASE(0x6C1B2E8);
        const uintptr_t LuaH_DummyNode                   = REBASE(0x6C1B1A0);
        const uintptr_t NewUserdataTagged                = REBASE(0x24C5A70);
        const uintptr_t Throw                            = REBASE(0x24C7860);
        // Unused; c1f9 address was not re-verified for 52ce.
        const uintptr_t CallInternal                     = 0;
        const uintptr_t CallYieldable                    = REBASE(0x24C7940);
        const uintptr_t Execute                          = REBASE(0x25052F0);
        const uintptr_t ExecuteSingleStep                = REBASE(0x24F8790);
        // Unused; c1f9 address was not re-verified for 52ce.
        const uintptr_t GetTypeName                      = 0;
        const uintptr_t GetObjectTypeName                = REBASE(0x255CEB0);
        const uintptr_t GetObjectTypeNameString          = REBASE(0x255CD20);
        const uintptr_t GetLine                          = REBASE(0x24E2A40);
        const uintptr_t LuaNil                           = REBASE(0x6C1B2E8);
        const uintptr_t LuaDummy                         = REBASE(0x6C1B1A0);
        const uintptr_t LuauExecute                      = REBASE(0x24F7F30);
        const uintptr_t LuaDThrow                        = REBASE(0x24C7860);
        const uintptr_t LuaVMLoad                        = REBASE(0x200D800);
        const uintptr_t LuaRef                           = REBASE(0x24C61B0);
        constexpr int   OpcodeMultiplierValue            = 227;
        inline int      OpcodeMultiplier                 = OpcodeMultiplierValue;
        const uintptr_t LuaC_Step                        = REBASE(0x24E2390);
        const uintptr_t GcStep                           = REBASE(0x24E2120);
        const uintptr_t Freeobj                          = REBASE(0x24E0A30);
        const uintptr_t Luau_Load                        = REBASE(0x24E59D0);
    }

    const uintptr_t LuaD_throw                           = REBASE(0x24C7860);
    const uintptr_t luaF_freeproto                       = REBASE(0x2552E10);
    const uintptr_t luaF_newproto                        = REBASE(0x2551F40);
    const uintptr_t luaL_argerrorL                       = REBASE(0x24D00B0);
    const uintptr_t currfuncname                         = REBASE(0x1F5AB40);
    const uintptr_t luaG_runerrorL                       = REBASE(0x24E3B50);
    const uintptr_t luaO_pushvfstring                    = REBASE(0x25691E0);
    const uintptr_t luaD_rawrunprotected                 = REBASE(0x24C7830);
    const uintptr_t luaA_toobject                        = REBASE(0x24C1830);
    const uintptr_t lua_pushvfstring                     = REBASE(0x24C2C60);
    const uintptr_t pseudo2addr                          = REBASE(0x24C1760);
    const uintptr_t lua_clock                            = REBASE(0x254D150);

    namespace LuaError {
        const uintptr_t readonlyerror                    = REBASE(0x24E3080);
        const uintptr_t methoderror                      = REBASE(0x24E3040);
        const uintptr_t indexerror                       = REBASE(0x24E2F40);
        const uintptr_t ordererror                       = REBASE(0x24E2EC0);
        const uintptr_t forerrorL                        = REBASE(0x24E2D90);
    }

    const uintptr_t newpage                              = REBASE(0x254DA00);
    const uintptr_t newclasspage                         = REBASE(0x254E360);
    const uintptr_t freeclasspage                        = REBASE(0x254D820);
    const uintptr_t freeblock                            = REBASE(0x254D250);
    const uintptr_t luaM_free                            = REBASE(0x254D310);
    const uintptr_t luaM_freegco                         = REBASE(0x254D3C0);
    const uintptr_t luaM_visitgco                        = REBASE(0x254D5B0);
    const uintptr_t luaM_toobig                          = REBASE(0x254D1F0);

    namespace Signal {
        namespace SignalSlot {
            constexpr uintptr_t disconnected     = 0x20;
            constexpr uintptr_t engineDisconnect = 0x20;
            constexpr uintptr_t isSubmitTask     = 0xB4;
            constexpr uintptr_t isOnce           = 0xB5;
            constexpr uintptr_t onceFired        = 0xB6;
            namespace Refs {
                constexpr uintptr_t luaThreadRefId = 0x30;
                constexpr uintptr_t functionRefId  = 0x34;
            }
        }
        const uintptr_t FunctionSlotVftable          = REBASE(0x7564FD0);
        const uintptr_t FunctionSlotAlternateVftable = REBASE(0x7564E50);
        const uintptr_t WaitSlotVftable              = REBASE(0x7564D30);
        const uintptr_t SlotVtableLua                = REBASE(0x7564FD0);
        const uintptr_t SlotVtableLuaProtected       = REBASE(0x7564E50);
        const uintptr_t SlotVtableWait               = REBASE(0x7564D30);
    }

    namespace Slot_wrapper {
        constexpr uintptr_t weak_object_ref   = 0xA0;
        constexpr uintptr_t thread            = 0x28;
        constexpr uintptr_t weak_object_ref_candidates[] = { 0xA0, 0x90, 0x60, 0x28, 0x38, 0x80, 0x68, 0x88 };
    }

    namespace Connection {
        constexpr uintptr_t next                   = 0x10;
        constexpr uintptr_t enabled                = 0x20;
        constexpr uintptr_t slot_wrapper           = 0x30;
        constexpr uintptr_t slot_scan_first        = 0x08;
        constexpr uintptr_t slot_scan_last         = 0x80;
        constexpr uintptr_t userdata_slot_alias    = 0x08;
        constexpr uintptr_t userdata_slot_alias_bias = 0x08;
        constexpr uintptr_t userdata_impl_scan_last  = 0x50;
        constexpr uintptr_t Invoke            = 0x8;
        constexpr uintptr_t Next              = 0x10;
        constexpr uintptr_t Prev              = 0x18;
        constexpr uintptr_t Signal            = 0x20;
        constexpr uintptr_t Destroy           = 0x28;
        constexpr uintptr_t Slot              = 0x30;
        constexpr uintptr_t SlotControl       = 0x38;
        constexpr uintptr_t Size              = 0x40;
        constexpr uintptr_t SlotName          = 0x28;
        constexpr uintptr_t SlotThreadRef     = 0x90;
        constexpr uintptr_t SlotInvokeSlot    = 0x18;
        constexpr uintptr_t SlotCancelled     = 0x20;
        constexpr uintptr_t SlotOnce          = 0xB5;
        constexpr uintptr_t SlotConsumed      = 0xB6;
        constexpr uintptr_t SlotWaitingThread = 0x38;
        constexpr uintptr_t SlotKind          = 0x50;
        constexpr uintptr_t SlotCallbackRef   = 0x68;
    }
    namespace ThreadRef {
        constexpr uintptr_t Ref         = 0x10;
        constexpr uintptr_t Control     = 0x18;
        constexpr uintptr_t Thread      = 0x28;
        constexpr uintptr_t ThreadRefId = 0x30;
        constexpr uintptr_t ValueRefId  = 0x34;
    }
    namespace Signals {
        const uintptr_t FireTouchInterest      = REBASE(0x155F570);
        const uintptr_t DisconnectConnect      = REBASE(0x1FD8790);
        const uintptr_t IterBegin              = REBASE(0x4FA7E00);
        const uintptr_t IterEnd                = REBASE(0x4FA7E80);
        const uintptr_t Connect                = REBASE(0x4FA7A30);
        const uintptr_t BodyInit               = REBASE(0x4FA8940);
        const uintptr_t ConnectionRelease      = REBASE(0x4FA7790);
        const uintptr_t ConnectionHead         = 0x8;
        const uintptr_t GuardMask              = 0x10;
        const uintptr_t IterGuard              = 0x14;
        const uintptr_t Weaks                  = 0x4;
        const uintptr_t IteratorCurrent        = 0x8;
    }

    namespace jobs_offsets {
        const uintptr_t start         = 0xC8;
        const uintptr_t end           = 0xD0;
        const uintptr_t scriptContext = 0x1C0;
        const uintptr_t job_name      = 0x18;
    }
    namespace TaskScheduler {
        const uintptr_t Pointer           = REBASE(0x939D9D8);
        const uintptr_t FrameTimeSlot     = 0xB0;
        const uintptr_t JobStart          = 0xC8;
        const uintptr_t JobEnd            = 0xD0;
        const uintptr_t JobEntryStride    = 0x10;
        const uintptr_t JobNameOffsets[2] = { 0x18, 0xF8 };
    }

    namespace RunService {
        constexpr uintptr_t RenderStepBindings = 0x110;
        namespace BindingTree {
            constexpr uintptr_t left     = 0x0;
            constexpr uintptr_t parent   = 0x8;
            constexpr uintptr_t right    = 0x10;
            constexpr uintptr_t isNil    = 0x19;
            constexpr uintptr_t priority = 0x20;
            constexpr uintptr_t vecFirst = 0x28;
            constexpr uintptr_t vecLast  = 0x30;
        }
        namespace Binding {
            constexpr uintptr_t stride         = 0x50;
            constexpr uintptr_t name           = 0x0;
            constexpr uintptr_t nameSize       = 0x10;
            constexpr uintptr_t nameCaps       = 0x18;
            constexpr uintptr_t callbackObject = 0x30;
        }
        namespace CallbackRef {
            constexpr uintptr_t owner         = 0x10;
            constexpr uintptr_t thread        = 0x28;
            constexpr uintptr_t threadRefId   = 0x30;
            constexpr uintptr_t functionRefId = 0x34;
        }
        constexpr uintptr_t MaxNameLength      = 0x400;
        constexpr int       MaxPriorityBuckets = 4096;
        constexpr int       MaxBindingsPerNode = 4096;
        constexpr uint32_t  MaxRefId           = 0x00FFFFFF;
    }

    namespace DataModel {
        const uintptr_t Children                         = 0x70;
        const uintptr_t InstanceSubobject                = 0x1F0;
        // Confirmed live on 52ce: the DataModel PlaceId accessor getter
        // (RVA 0xAEC6C0, property object table entry name "PlaceId") is
        //   mov rax, [rcx + 0xC8]; ret
        // where rcx is the full DataModel base (Instance - 0x1F0, same base
        // the accessor's thunk derives with `lea rax,[rdx-0x1F0]`), not the
        // Instance subobject returned by GetDataModel. The rbxoffsets
        // reflection value 0x1A8 has a class-dependent adjustment applied;
        // the raw getter displacement 0xC8 is what matches memory.
        const uintptr_t PlaceId                          = 0xC8;
        const uintptr_t FakeDataModelToDataModel         = 0x1F8;
        const uintptr_t FakeDataModelPointer             = REBASE(0x940D350);
        const uintptr_t InParallelPhase                  = 0x58D;
        const uintptr_t GameLoaded                       = 0x5E8;
        const uintptr_t IsLoaded                         = 0x480;
    }
    namespace Miscellaneous {
        const uintptr_t FakeDatamodelPOINTER             = REBASE(0x940D350);
        const uintptr_t DataModel                        = 0x1F8;
        const uintptr_t ScriptContext                    = 0x440;
        const uintptr_t GetScriptContext                 = REBASE(0xF604C0);
        const uintptr_t Children                         = 0x70;
        const uintptr_t Parent                           = 0x60;
        const uintptr_t GameLoaded                       = 0x5E8;
        const uintptr_t IsLoaded                         = 0x480;
    }

    namespace ScriptContext {
        // ScriptContextResume expects the context base with +0xA78 (engine
        // call sites all pass [context + 0xA78]). Passing +0xA60 resumes
        // against a context 0x18 bytes early, so the resumed thread's
        // getDataModel() reads the wrong weak pointer and faults at +0x6A8.
        const uintptr_t Face                             = 0xA78;
        const uintptr_t RequireBypass                    = 0xB58;
        const uintptr_t DataModel                        = 0x60;
        const uintptr_t ModuleLoader                     = 0;
        const uintptr_t StartedModules                   = 0;
        const uintptr_t ExtraSpaceLink                   = 0;
    }

    namespace StartedModuleSet {
        constexpr uintptr_t Head                         = 0x0;
        constexpr uintptr_t Count                        = 0x8;
        constexpr uintptr_t NodeLeft                     = 0x0;
        constexpr uintptr_t NodeParent                   = 0x8;
        constexpr uintptr_t NodeRight                    = 0x10;
        constexpr uintptr_t NodeIsNil                    = 0x19;
        constexpr uintptr_t NodeWeakPtr                  = 0x20;
        constexpr uintptr_t NodeWeakCtrl                 = 0x28;
    }

    namespace BasePart {
        const uintptr_t Primitive                        = 0x178;
        namespace PrimitiveStructure {
            const uintptr_t Overlap                      = 0x200;
        }
    }
    namespace Primitive {
        const uintptr_t Part       = 0x178;
        const uintptr_t World      = 0x200;
        const uintptr_t Owner      = 0x48;
        const uintptr_t OwnerBias  = 0x10;
        const uintptr_t ProbeFirst = 0x100;
        const uintptr_t ProbeLast  = 0x400;
    }

    namespace Instance {
        const uintptr_t ClassDescriptor                  = 0x18;
        const uintptr_t SharedRefControl                 = 0x10;
        const uintptr_t SharedRefUseCount                = 0x8;
        const uintptr_t Properties                       = 0x28;
        const uintptr_t Parent                           = 0x60;
        const uintptr_t NameContainer                    = 0x68;
    }

    namespace ClassDescriptor {
        const uintptr_t Name                             = 0x8;
    }

    namespace Reflection {
        const uintptr_t ClassDescriptor         = 0x18;
        const uintptr_t ClassName               = 0x8;
        const uintptr_t GetProperty             = REBASE(0x1DEB430);
        const uintptr_t GetPropertyData         = REBASE(0x1DEE5D0);
        const uintptr_t PropertyName            = 0x8;
        const uintptr_t PropertyTypeInfo        = 0x70;
        const uintptr_t PropertyGetSet          = 0xB8;
        const uintptr_t PropertyBitFlags        = 0xB4;
        const int       PropertyScriptableBit   = 4;
        // Unused; global not re-verified for 52ce.
        const uintptr_t SharedStringTag         = 0;
        const uintptr_t PropertyAccessorGetSlot = 0x18;
        const uintptr_t PropertyAccessorSetSlot = 0x20;
        const uintptr_t TypeId                  = 0x30;
        const uint32_t  SharedStringTypeId      = 63;
    }
    namespace Property {
        const uintptr_t Name                             = 0x8;
        const uintptr_t LockSlot                         = 0x44;
        const uintptr_t TypeInfo                         = 0x70;
        const uintptr_t Flags                            = 0xB4;
        const uintptr_t GetSet                           = 0xB8;
        const uintptr_t GetSetRef                        = 0xC0;
        const uintptr_t GetSetVftGetter                  = 0x18;
        const uintptr_t GetSetVftSetter                  = 0x20;
        const uintptr_t RefDescriptorVftGetValue         = 0x100;
        const uintptr_t EnumDescriptorVftGetValue        = 0x110;
        const uintptr_t ValueGetUnavailable              = REBASE(0xCA2C90);
        const uintptr_t ValueSetUnavailable              = REBASE(0x7F9970);
        const uintptr_t OptionalCoordinateFrameDtor      = 0;
        const uintptr_t IdentityCoordinateFrame          = 0;
        const uintptr_t OptionalCoordinateFrameEngaged   = 0x2;
        const uintptr_t OptionalCoordinateFrameTagMask   = 0x3;
        const uintptr_t NetAssetRefRelease               = 0;
        const uintptr_t NetAssetRefHandleGuid            = 0x10;
        const uintptr_t NetAssetRefHandleType            = 0x20;
        const uintptr_t NetAssetManagerGet               = 0;
        const uintptr_t NetAssetProxyHolder              = 0x8;
        const uintptr_t SolidMeshSize                    = 0;
        const uintptr_t SolidMeshWrite                   = 0;
        const uintptr_t SharedRepWeakCount               = 0xC;
        const uintptr_t PushContent                      = 0;
        const uintptr_t ContentSourcePayload             = 0x10;
        const uintptr_t FacsControlsVector               = 0x20;
        const uintptr_t StringTidy                       = 0;
        const uintptr_t FloatVectorTidy                  = 0;
        const uintptr_t SharedCountRelease               = 0;
        constexpr uint32_t ContentSourceTypeMax          = 4;
        constexpr uint32_t FlagScriptable                = 4;
    }

    namespace TypeInfo {
        const uintptr_t Name                             = 0x8;
        const uintptr_t TypeNum                          = 0x30;
    }
    namespace EnumItem {
        const uintptr_t Name                             = 0x8;
        const uintptr_t Value                            = 0x30;
    }
    namespace AssetContentMap {
        const uintptr_t Size                             = 0x0;
        const uintptr_t Capacity                         = 0x4;
        const uintptr_t Control                          = 0x18;
        const uintptr_t Slots                            = 0x20;
        const uintptr_t BucketShift                      = 0xC;
        const uintptr_t HeaderHighWater                  = 0x4;
        const uintptr_t HeaderLeafWordBase               = 0x10;
        const uintptr_t HeaderBitmap                     = 0x18;
        const uintptr_t SlotStride                       = 0x50;
        const uintptr_t SlotKey                          = 0x0;
        const uintptr_t SlotValue                        = 0x20;
        // Unused; not re-verified for 52ce.
        const uintptr_t Destroy                          = 0;
    }

    namespace Events {
        // Unused; candidates 0x1DE9EE0 / 0x1DE9F50 were not confirmed for 52ce.
        const uintptr_t FindDescriptor          = 0;
        const uintptr_t ClassDescriptorEventMap = 0x210;
        const uintptr_t DescriptorName          = 0x8;
        const uintptr_t DescriptorOwner         = 0x30;
        const uintptr_t DescriptorMemberOffset  = 0x90;
        const uintptr_t ConnectSlot             = 0x8;
        const uintptr_t IsScriptableSlot        = 0x18;
    }
    namespace Callbacks {
        const uintptr_t Assign                   = REBASE(0x1FEE770);
        const uintptr_t DescriptorMemberOffset   = 0x88;
        const uintptr_t DescriptorMemberFunction = 0x90;
        const uintptr_t Target                   = 0x18;
        const uintptr_t FunctorState             = 0x0;
        const uintptr_t StateThreadRef           = 0x20;
    }
    namespace Requested {
        const uintptr_t ClassMemberMap       = 0x1E8;
        const uintptr_t ClassMembers         = 0x1E8;
        const uintptr_t MemberKindCallback   = 4;
        const uintptr_t ExecutionOwner       = 0x100;
        const uintptr_t ParallelFlag         = 0x58D;
        const uintptr_t TypeIdOffset         = 0x30;
        const uintptr_t TypeName             = 0x8;
        const int       KindInt              = 2;
        const int       KindInt64            = 3;
        const int       KindFloat            = 4;
        const int       KindDouble           = 5;
        const int       KindInstance         = 8;
        const uintptr_t DescriptorParameters = 0x60;
        const uintptr_t SourcePublishSlot    = 0x18;
        const uintptr_t CallbackAsynchronous = 0x80;
        const uintptr_t CallbackStorage      = 0x88;
        // Unused; the c1f9 values point at code (not vtables) in 52ce.
        const uintptr_t LuaAsyncVtable       = 0;
        const uintptr_t LuaSyncVtable        = 0;
        const uintptr_t FunctionManager      = 0x18;
        const uintptr_t AsyncWrapperFunction = 0x10;
        const uintptr_t SignalDisconnect     = REBASE(0x4FA7240);
        const uintptr_t InsertSignalNode     = REBASE(0x4FA7A30);
        const uintptr_t ReleaseSignalNode    = REBASE(0x4FA7790);
        // Unused; global not re-verified for 52ce.
        const uintptr_t SignalTagStorage     = 0;
        const uintptr_t LockSignal           = REBASE(0x394D8F0);
        const uintptr_t UnlockSignal         = REBASE(0x394D960);
        const uintptr_t ModuleGlobalState    = 0x130;
        const uintptr_t ModuleState          = 0x138;
        const uintptr_t ModuleSharedStates   = 0x160;
        const uintptr_t ScriptContextModules = 0xC0;
        const uintptr_t ParentLocked         = 0x94;
        const uintptr_t ReadVariant          = REBASE(0x1F67800);
        const uintptr_t PushVariant          = REBASE(0x1F6F120);
        const uintptr_t VariantOperations    = 0x8;
        const uintptr_t VariantData          = 0x10;
        const uintptr_t VariantDestroySlot   = 0x10;
        const uintptr_t VariantSize          = 0x50;
        const uintptr_t VmOwner              = 0x1A0;
        const uintptr_t VmState              = 0x118;
        const uintptr_t ActorVm              = 0x290;
        const uintptr_t SharedScriptVmState  = 0x30;
        const uintptr_t LiveThread           = 0x28;
        const uintptr_t Pool                 = 0x180;
        const uintptr_t PoolStride           = 0x320;
        const uintptr_t Guard                = 0x178;
        const uintptr_t QueueOffset          = 0xF10;
        const uintptr_t CreateThreadRef      = REBASE(0x1FCE8A0);
        const uintptr_t LockThreadRef        = REBASE(0xB44F00);
        const uintptr_t DestroyThreadRef     = REBASE(0x1FCEDA0);
        const uintptr_t QueueParallel        = REBASE(0x20F14D0);
        const uintptr_t GetVm                = REBASE(0x2019230);
    }

    namespace RemoteEvent {
        const uintptr_t OwningInstance                   = 0x18;
        const uintptr_t SignatureFromDescriptor          = 0x60;
        const uintptr_t SignatureEndFromDescriptor       = 0x68;
        const uintptr_t SignatureTypesStart              = 0x8;
        const uintptr_t SignatureNameStart               = 0x0;
        const uintptr_t SignatureTypeStride              = 0x70;
        const uintptr_t RaiseEventVftSlot                = 0x18;
    }

    namespace Scripts {
        const uintptr_t RequireBypass               = 0xB58;
        const uintptr_t LocalScriptByteCode         = 0x178;
        const uintptr_t ModuleScriptByteCode        = 0x120;
        const uintptr_t LocalScriptProtectedString  = 0x170;
        const uintptr_t ModuleScriptProtectedString = 0x118;
        const uintptr_t GetHash                     = REBASE(0x2020470);
    }
    namespace BytecodeOffset {
        const uintptr_t Pointer     = 0x18;
        const uintptr_t Size        = 0x28;
        const uintptr_t SweepFirst  = 0x40;
        const uintptr_t SweepLast   = 0x400;
        const uintptr_t ChaseFirst  = 0x100;
        const uintptr_t ChaseLast   = 0x1C0;
        const uintptr_t ChaseStride = 0x40;
    }
    namespace LocalScript {
        const uintptr_t Actor                            = 0x60;
        const uintptr_t ProtectedString                  = 0x178;
    }
    namespace ModuleScript {
        const uintptr_t ProtectedString                  = 0x120;
        const uintptr_t VmSlotKey                        = 0x130;
        const uintptr_t VmSlotRecord                     = 0x138;
        const uintptr_t VmSlotMap                        = 0x160;
        const uintptr_t Size                             = 0x168;
        constexpr uintptr_t SlotTagMask                  = 0x7;
    }
    namespace ModuleState {
        constexpr uintptr_t State                        = 0x0;
        constexpr uintptr_t Vm                           = 0x10;
        constexpr uintptr_t ResultRef                    = 0x18;
        constexpr uintptr_t WeakRef                      = 0x1C;
        constexpr uintptr_t Size                         = 0x28;
        constexpr uint8_t   Loaded                       = 3;
    }
    namespace ModuleStateMap {
        constexpr uintptr_t ListHead                     = 0x8;
        constexpr uintptr_t Count                        = 0x10;
        constexpr uintptr_t NodeNext                     = 0x0;
        constexpr uintptr_t NodeKey                      = 0x10;
        constexpr uintptr_t NodeRecord                   = 0x18;
    }
    namespace ProtectedString {
        const uintptr_t Data                             = 0x18;
        const uintptr_t Size                             = 0x28;
        const uintptr_t Kind                             = 0x10;
        const uintptr_t Holder                           = 0x20;
        const uintptr_t HolderData                       = 0x10;
        const uintptr_t HolderSize                       = 0x18;
    }

    namespace RenderView {
        const uintptr_t RenderJobToView                  = 0x1E0;
        const uintptr_t ViewToDevice                     = 0x10;
        const uintptr_t DeviceToSwapChain                = 0x80;
    }

    namespace RakNet {
        // Verified against the version-52ce6b53b208434f image: RTTI COL for
        // .?AVRakPeer@RakNet@@ sits at 0x7D2EA80, so the vtable starts at
        // 0x75B0978 (slot 0 = 0x322A930, slot 25 = 0x3231A60 SendShared,
        // slot 30 = 0x3231E10 receive pump, 128 slots).
        // NetworkStream COL @0x7CC67F8, BitStream COL @0x7D2EED0.
        const uintptr_t       PeerVTable        = REBASE(0x75B0978);
        const int             VTableSlotCount   = 128;
        const int             SendSlot          = 25;
        const int             ReceiveSlot       = 30;
        // Stream implementations passed to SendShared (slot 25):
        // NetworkStream slot 1 returns data (+0x10), slot 2 returns byte
        // length (+0x30). BitStream slot 1 returns data (+0x20), slot 2
        // returns (bitsUsed + 7) >> 3 with bitsUsed at +0x10.
        const uintptr_t       NetworkStreamVTable = REBASE(0x75606A8);
        const uintptr_t       BitStreamVTable     = REBASE(0x75B11C8);
        const uintptr_t       NetworkStreamData   = 0x10;
        const uintptr_t       NetworkStreamLength = 0x30;
        const uintptr_t       BitStreamBitsUsed   = 0x10;
        const uintptr_t       BitStreamData       = 0x20;
        const uint32_t        JobToPeerOff      = 0x1E0;
        constexpr const char* JobNameSend       = "Net Peer Send";
        constexpr const char* JobNameRecv       = "Net PacketReceive";
    }
    namespace Raknet {
        const uintptr_t SendRaw               = REBASE(0x3231520);
        const uintptr_t SendStream            = REBASE(0x32317F0);
        const uintptr_t SendShared            = REBASE(0x3231A60);
        const uintptr_t ReceivePop            = REBASE(0x3231CA0);
        const uintptr_t SerializePing         = REBASE(0x4E33000);
        const uintptr_t UseRbxTransportClient = REBASE(0x86F2578);
        const uintptr_t PacketLength          = 0x30;
        const uintptr_t PacketData            = 0x38;
        // Receive-pump ring queue inside RakPeer (confirmed by 52ce disasm of
        // ReceivePop 0x3231CA0 and the pump 0x3231E10): mutex +0x820, array
        // +0x828, head +0x830, tail +0x834, capacity +0x838; per-packet object
        // keeps byte length at +0x30 and payload pointer at +0x38.
        const uintptr_t QueueArray            = 0x828;
        const uintptr_t QueueHead             = 0x830;
        const uintptr_t QueueTail             = 0x834;
        const uintptr_t QueueCapacity         = 0x838;
        const uintptr_t PacketLengthOff       = 0x30;
        const uintptr_t PacketDataOff         = 0x38;
    }
    namespace RbxTransport {
        // Verified against version-52ce6b53b208434f RTTI:
        // .?AVRbxTransportConnection@NetworkBase@RBX@@ COL sits at 0x7D8A2D0,
        // vtable starts at 0x76191D8 (29 slots, 0x1D). Slot 0 = 0x45EBFA0
        // destructor, slot 6 = 0x45EC0C0 SendRaw, slot 7 = 0x45EC3A0 Send.
        const uintptr_t       ConnVTable          = REBASE(0x76191D8);
        const int             VTableSlotCount     = 29;
        const int             SendSlot            = 7;
        const int             SendRawSlot         = 6;
        const uintptr_t       Send                = REBASE(0x45EC3A0);
        const uintptr_t       SendRaw             = REBASE(0x45EC0C0);
        const int             ConnShadowSlots     = 29;
        namespace RakNetConn {
            const uintptr_t   VTable              = 0;
        }
        const int             PayloadDataSlot     = 1;
        const uint32_t        PayloadLenOff       = 0x030;
        const uint32_t        RawPayloadDataOff   = 0x010;
        const uint32_t        RawPayloadLenOff    = 0x030;
        namespace Client {
            // 52ce: Client RTTI COL @0x7DC8FA0 / 0x7DC8F78, MainVTable
            // 0x7670740, InterfaceVTable 0x76706E0 (slot 2 = OnReceive).
            const uintptr_t   MainVTable           = REBASE(0x7670740);
            const uintptr_t   InterfaceVTable      = REBASE(0x76706E0);
            const uint32_t    InterfaceVPtrOff     = 0x98;
            const int         InterfaceSlotCount   = 11;
            const int         OnReceiveSlot        = 2;
            const uintptr_t   OnReceive            = REBASE(0x4D23DD0);
            const uint32_t    OwnerConnOff         = 0xF78;
            const uint32_t    OwnerConnScanLimit   = 0x1200;
        }
    }

    namespace SharedString {
        const uintptr_t NodeString = 0x18;
        const uintptr_t NodeRefCount = 0x40;
        const uintptr_t Release = 0;
    }

    const uintptr_t ConnectionDisconnect                 = REBASE(0x1FD8790);
    const uintptr_t OpcodeDecodeTable                    = REBASE(0x77EBEA0);

    namespace Guards {
        const uintptr_t FreeBlockFault = REBASE(0x254D262);
        const uintptr_t FreeBlockFrame = 0x38;
        // Unused; c1f9 guards were not re-verified for 52ce.
        const uintptr_t VmDefaultCaseA = 0;
        const uintptr_t VmDefaultCaseB = 0;
        const uintptr_t ResumeSite     = REBASE(0x20EBF2B);
        const uintptr_t ResumeSkip     = REBASE(0x20EBFCD);
        const uintptr_t ResumeContinue = REBASE(0x20EBF32);
        constexpr size_t ResumeCmpSize = 7;
    }

    namespace ThreadRefIds {
        const uintptr_t Ref         = 0x10;
        const uintptr_t Control     = 0x18;
        const uintptr_t Thread      = 0x28;
        const uintptr_t ThreadRefId = 0x30;
        const uintptr_t ValueRefId  = 0x34;
    }
}

namespace ClientBuild
{
inline constexpr const char* Version = "version-52ce6b53b208434f";
}
