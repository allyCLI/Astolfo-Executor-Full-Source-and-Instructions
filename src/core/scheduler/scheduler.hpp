#pragma once

#include <Windows.h>

#include <lapi.h>
#include <lstate.h>

#include <string>

namespace task_scheduler
{
void TeleportHandler();

// Runs the executor on the game thread through the engine's window procedure.
// This is the Hyperion-safe alternative to the WaitingHybridScriptsJob vtable
// hook: the proc is invoked by the engine's own message pump.
void RunWindowMode();
const char* WindowModePhase();

uintptr_t GetDataModel();
uintptr_t GetScriptContext(uintptr_t DataModel);
uintptr_t GetJobByTypeName(const std::string& TypeName, uintptr_t DataModel = 0);

void RequestExecution(std::string Script);

// The host parks the executor when its window closes. Suspension drops every
// engine hook and Lua callback immediately; the bridge stays up so the next
// host session can re-arm the same mapping instead of mapping a second copy.
void RequestSuspend();
void RequestResume();
bool ExecutorSuspended();

// Queue pumping from a Lua callback that the engine already runs on its script
// thread (RunService.Heartbeat). Resuming yielded threads from the window
// procedure races the engine's DataModel lock and trips RBXCRASH "DM Lock
// Violation"; the heartbeat callback runs with that lock held by the same
// thread, so DataModel access is legal there.
void PumpExecution();
void ArmExecutionPump();
bool ExecutionPumpArmed();

void SetProtoCapabilities(Proto* Proto, uintptr_t* Capabilities);
void SetThreadCapabilities(lua_State* L, int Level, uintptr_t Capabilities);
void SetIdentity(lua_State* Thread, int Identity, bool IsInstance);

lua_State* GetLuaState(uintptr_t ScriptContext, uintptr_t Identity, uintptr_t Script);
} // namespace task_scheduler
