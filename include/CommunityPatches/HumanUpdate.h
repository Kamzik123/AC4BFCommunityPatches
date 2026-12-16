#pragma once

// A game-thread tick for modules: every callback runs inside each Human's update, on the thread that updates that Human.
//
// sub_16FA7D0 (Human update) calls sub_16BC160 at 0x16FAA43 with ecx = esi = the Human, on every path. Only one module can
// own a patch there (the core refuses overlapping patches), so the callbacks live in a shared block (CP_Api::GetSharedData):
// the first module that adds one patches the call, every later module only appends its callback.
//
// The update runs for every Human (NPCs too) and on several worker threads at once: a callback that only wants the player
// compares the Human with the player's (AIEntityHelper::GetHuman 0x13905A0 on World::GetPlayer) and guards itself against
// running twice at the same time.
//
// Add from ModuleLoad, after every check that can make it return false: the patch stays for the rest of the process.

#include "Module.h"

#include <Windows.h>
#include <cstdint>

namespace cp::HumanUpdate
{
	// human = the Human being updated
	using Callback = void(__cdecl*)(uint32_t human);

	constexpr uintptr_t CallAddr = 0x16FAA43;
	constexpr uint8_t CallBytes[5] = { 0xE8, 0x18, 0x17, 0xFC, 0xFF };
	constexpr uint32_t MaxCallbacks = 32;

	struct Shared
	{
		uintptr_t Original;
		volatile LONG Count;
		Callback Callbacks[MaxCallbacks];
	};

	inline Shared* Block = nullptr;
}

// Global names for the inline assembly
inline uintptr_t CPHumanUpdateOriginal = 0;

inline void __cdecl CPHumanUpdateDispatch(uint32_t human)
{
	cp::HumanUpdate::Shared* block = cp::HumanUpdate::Block;
	LONG count = block->Count;

	for (LONG i = 0; i < count; i++)
	{
		block->Callbacks[i](human);
	}
}

__declspec(naked) inline void CPHumanUpdateStub()
{
	__asm
	{
		pushad
		pushfd
		push ecx
		call CPHumanUpdateDispatch
		add esp, 4
		popfd
		popad
		jmp dword ptr [CPHumanUpdateOriginal]
	}
}

namespace cp::HumanUpdate
{
	inline bool Add(Callback callback)
	{
		Block = cp::GetSharedData<Shared>("HumanUpdate");

		if (!Block)
		{
			cp::LogError("Human update: shared block unavailable");

			return false;
		}

		if (Block->Count >= static_cast<LONG>(MaxCallbacks))
		{
			cp::LogError("Human update: no room for another callback");

			return false;
		}

		if (!Block->Original)
		{
			// First user: the call must still be the game's
			if (memcmp(reinterpret_cast<const void*>(CallAddr), CallBytes, sizeof(CallBytes)) != 0)
			{
				cp::LogError("Human update call at %08X differs", static_cast<unsigned>(CallAddr));

				return false;
			}

			uintptr_t original = reinterpret_cast<uintptr_t>(cp::Patch::Call(CallAddr, &CPHumanUpdateStub));

			if (!original)
			{
				cp::LogError("Human update hook not installed");

				return false;
			}

			CPHumanUpdateOriginal = original;
			Block->Original = original;
		}

		// The callback is in place before the count makes it visible to the stub
		Block->Callbacks[Block->Count] = callback;
		InterlockedIncrement(&Block->Count);

		return true;
	}
}
