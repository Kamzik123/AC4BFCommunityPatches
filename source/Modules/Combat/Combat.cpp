// Combat: lethal damage, more aggressive enemies, a parry window (a counter only works close to the hit), no normal block,
// no chain kills or slow motion, faster guard breaks and finishers, guards that defend more. Every part has its own
// switch, changes apply live. Presets in CommunityPatches\data\Combat\Presets. Ported from the AC4Combat ASI.
//
// Engine facts (AC4BFSP.exe, IDA):
//   0x173E7C0 DamageEvent compute (DamageEvent vtable slot 0x26EE204), thiscall(event, target, char* killed, int* newLife,
//     bool): damage from event+0xC (DamageLife) or the lookup 0x199A160, newLife = life - damage or -1 and killed = 1.
//     Target type = entity+0x9C & 7 (1 player, 2 NPC); ranged = event+0x1C bit 5. Scaling before the decision keeps the
//     game's own kill path.
//   0x115ACC0 player SetLife (CSrvPlayerHealth vtable slot 0x269BC38), thiscall(this, newLife); life s16 +0x5C, max +0x5E.
//   0x15D1080 / 0x15D1150 FightManager next attack / next decision delay -> double.
//   0x1260540 cdecl(out, entity, a3, accessor): accessor 0x17FCCB0 is the object both slow motion senders write into
//     (0x184D460 counter, 0x1805CC0 final kill), a null entity takes the function's own empty branch.
//   0x1529890 KillStreak::IsActive `mov al, [ecx+230h]; ret`. Double counters need the streak (0x18057F0), so the chain
//     kill switch answers "not active" everywhere except the double counter check and the streak start / stop / exit.
//   0x1862530 player counter response: the call at 0x1862601 to 0x17FCAD0 (counter input live) decides counter or block;
//     FightDamageEvent (edi there) +0x5C TimeOfImpact in seconds.
//   0x184C9D0 thiscall(fight, FightDamageEvent) retn 4: 2 = the defender goes into the defence state, 3 = the hit lands.
//     0x1D42020(fight) intent, +0xC28 the counter press flag. 0x1711500 cdecl(attacker, human) uncounterable.
//     FightDamageEvent +0x143 open defence attack, +0x147 CanOnlyBeBlockedToStun, +0x149 StreakAttackCount, +0x10 weapon
//     type, +0x58 attacker handle. 0x184B2C0 thiscall(fight, weaponType, 1) combo length. fight+0xDD0 defenceless.
//   0x1D5E6E0 ground chart state enter, thiscall(chart, u16 state) retn 4, fight = chart+0x74. Player guard break =
//     states 190-197 and 535, counter kill 283, counter follow-ups 285 / 286 / 297. Animation = 0x5FC110(*(entity+0x108)),
//     rate 0x667540 get, 0x6528B0 set + 0x652A40 mode 2 (the game's own per-move method 0x1811BE0).
//   0x6625D0 thiscall(anim, id, ...) retn 14h plays an animation: inside state 192 (the guard break strike) the id is
//     swapped for the counter break one learned from states 285 / 297 by move type (fight+0x1D8).
//   0x1804CD0 thiscall(fight, event) retn 4: counters from threat events (not melee hits); the press timer is at intent
//     +0xC10 (start) with the clock at *(intent+0xC2C), 30000 ticks a second.
//   0x17FD410 thiscall(fight, float seconds) retn 4 makes an NPC defenceless for that long.
//   FightSettings = *(*0x4DE6D48 + 0x834): ring caps +0x498 / +0x49C / +0x4A0, EnableNPCCombos +0x7E1,
//     EnableDoubleComboKills +0x7D3, double counter intervals +0x7D6 / +0x7D7, MinTargetsForKillCam +0x7AB,
//     DisableSpecialCameras +0x7CA.

#include <CommunityPatches/HumanUpdate.h>
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <intrin.h>
#include <string>
#include <vector>

CP_MODULE("Combat", "1.0.0", "Gameplay", "Lethal damage, aggressive enemies, a parry window, faster guard breaks and finishers")

namespace
{
	// ------------------------------------------------------------------ settings

	struct Config
	{
		bool Enabled = false;
		bool LogDamage = false;
		int LogLines = 400;
		bool LogStates = false;

		bool Lethal = true;
		float PlayerDamageMult = 3.0f;
		float NPCDamageMult = 3.0f;
		float RangedDamageMult = 2.0f;
		bool NoPlayerRegen = true;

		bool Aggro = true;
		float AttackDelayScale = 0.4f;
		float DecisionDelayScale = 0.5f;
		int TotalMaxFighters = 0;
		int MaxFightersPlayerInner = 0;
		int MaxFightersNPCInner = 0;
		int NPCCombos = -1;

		bool NoChainKills = true;
		bool DoubleCounters = true;
		int DCInitialEvery = 0;
		int DCEvery = 0;

		bool Parry = true;
		float ParryWindow = 0.30f;
		bool ParryLogOnly = false;
		float ParryMissLockout = 0.5f;
		float RangedWindow = 0.35f;
		bool BlockDisable = true;

		bool GuardBreak = true;
		float GuardBreakSpeed = 1.15f;
		float CounterBreakSpeed = 0.0f; // 0 = same as GuardBreakSpeed
		bool UseCounterAnim = true;
		int CounterAnimState = 297;

		bool Finishers = true;
		float FinisherSpeed = 1.15f;
		bool FinisherSyncVictim = true;
		std::string ExtraStates;

		bool GuardDefense = true;
		float DefenselessScale = 0.5f;
		bool LateComboBlock = true;
		float BlockChance = 0.75f;
		int BlockEarlier = 0;

		bool NoSlowMo = true;
		bool NoKillCam = true;
	};

	Config Settings;
	const Config Defaults;

	float Clamp(float value, float min, float max)
	{
		return value < min ? min : value > max ? max : value;
	}

	int Clamp(int value, int min, int max)
	{
		return value < min ? min : value > max ? max : value;
	}

	void Sanitize(Config& c)
	{
		c.RangedWindow = Clamp(c.RangedWindow, 0.05f, 1.0f);
		c.FinisherSpeed = Clamp(c.FinisherSpeed, 0.25f, 4.0f);
		c.DefenselessScale = Clamp(c.DefenselessScale, 0.0f, 4.0f);
		c.BlockChance = Clamp(c.BlockChance, 0.0f, 1.0f);
		c.BlockEarlier = Clamp(c.BlockEarlier, 0, 8);
		c.GuardBreakSpeed = Clamp(c.GuardBreakSpeed, 0.25f, 4.0f);
		c.CounterBreakSpeed = c.CounterBreakSpeed <= 0.0f ? 0.0f : Clamp(c.CounterBreakSpeed, 0.25f, 4.0f);

		if (c.CounterAnimState != 285 && c.CounterAnimState != 297)
		{
			c.CounterAnimState = 297;
		}
	}

	// Every setting with its section and key, for the module ini and the presets
	enum class Kind
	{
		Bool,
		Int,
		Float,
		String,
	};

	struct Field
	{
		const char* Section;
		const char* Key;
		Kind Type;
		size_t Offset;
	};

#define CP_FIELD(section, key, type, member) { section, key, Kind::type, offsetof(Config, member) }

	const Field Fields[] =
	{
		CP_FIELD("General", "Enabled", Bool, Enabled),
		CP_FIELD("General", "LogDamage", Bool, LogDamage),
		CP_FIELD("General", "LogLines", Int, LogLines),
		CP_FIELD("General", "LogStates", Bool, LogStates),
		CP_FIELD("Lethal", "Enabled", Bool, Lethal),
		CP_FIELD("Lethal", "PlayerDamageMult", Float, PlayerDamageMult),
		CP_FIELD("Lethal", "NPCDamageMult", Float, NPCDamageMult),
		CP_FIELD("Lethal", "RangedDamageMult", Float, RangedDamageMult),
		CP_FIELD("Lethal", "NoPlayerRegen", Bool, NoPlayerRegen),
		CP_FIELD("Aggression", "Enabled", Bool, Aggro),
		CP_FIELD("Aggression", "AttackDelayScale", Float, AttackDelayScale),
		CP_FIELD("Aggression", "DecisionDelayScale", Float, DecisionDelayScale),
		CP_FIELD("Aggression", "TotalMaxFighters", Int, TotalMaxFighters),
		CP_FIELD("Aggression", "MaxFightersPlayerInner", Int, MaxFightersPlayerInner),
		CP_FIELD("Aggression", "MaxFightersNPCInner", Int, MaxFightersNPCInner),
		CP_FIELD("Aggression", "NPCCombos", Int, NPCCombos),
		CP_FIELD("ChainKills", "Disable", Bool, NoChainKills),
		CP_FIELD("DoubleCounters", "Enabled", Bool, DoubleCounters),
		CP_FIELD("DoubleCounters", "InitialEvery", Int, DCInitialEvery),
		CP_FIELD("DoubleCounters", "Every", Int, DCEvery),
		CP_FIELD("Parry", "Enabled", Bool, Parry),
		CP_FIELD("Parry", "Window", Float, ParryWindow),
		CP_FIELD("Parry", "LogOnly", Bool, ParryLogOnly),
		CP_FIELD("Parry", "MissLockout", Float, ParryMissLockout),
		CP_FIELD("Parry", "RangedWindow", Float, RangedWindow),
		CP_FIELD("Block", "Disable", Bool, BlockDisable),
		CP_FIELD("GuardBreak", "Enabled", Bool, GuardBreak),
		CP_FIELD("GuardBreak", "Speed", Float, GuardBreakSpeed),
		CP_FIELD("GuardBreak", "CounterBreakSpeed", Float, CounterBreakSpeed),
		CP_FIELD("GuardBreak", "UseCounterAnim", Bool, UseCounterAnim),
		CP_FIELD("GuardBreak", "CounterAnimState", Int, CounterAnimState),
		CP_FIELD("Finishers", "Enabled", Bool, Finishers),
		CP_FIELD("Finishers", "Speed", Float, FinisherSpeed),
		CP_FIELD("Finishers", "SyncVictim", Bool, FinisherSyncVictim),
		CP_FIELD("Finishers", "ExtraStates", String, ExtraStates),
		CP_FIELD("GuardDefense", "Enabled", Bool, GuardDefense),
		CP_FIELD("GuardDefense", "DefenselessScale", Float, DefenselessScale),
		CP_FIELD("GuardDefense", "LateComboBlock", Bool, LateComboBlock),
		CP_FIELD("GuardDefense", "BlockChance", Float, BlockChance),
		CP_FIELD("GuardDefense", "BlockEarlier", Int, BlockEarlier),
		CP_FIELD("SlowMo", "Disable", Bool, NoSlowMo),
		CP_FIELD("SlowMo", "DisableKillCam", Bool, NoKillCam),
	};

#undef CP_FIELD

	template <class T>
	T& Member(Config& c, const Field& f)
	{
		return *reinterpret_cast<T*>(reinterpret_cast<uint8_t*>(&c) + f.Offset);
	}

	template <class T>
	const T& Member(const Config& c, const Field& f)
	{
		return *reinterpret_cast<const T*>(reinterpret_cast<const uint8_t*>(&c) + f.Offset);
	}

	void LoadSettings()
	{
		Config c;

		for (auto& f : Fields)
		{
			switch (f.Type)
			{
			case Kind::Bool:
				Member<bool>(c, f) = cp::Config::GetBool(f.Section, f.Key, Member<bool>(Defaults, f));
				break;
			case Kind::Int:
				Member<int>(c, f) = cp::Config::GetInt(f.Section, f.Key, Member<int>(Defaults, f));
				break;
			case Kind::Float:
				Member<float>(c, f) = cp::Config::GetFloat(f.Section, f.Key, Member<float>(Defaults, f));
				break;
			case Kind::String:
				Member<std::string>(c, f) = cp::Config::GetString(f.Section, f.Key, Member<std::string>(Defaults, f).c_str());
				break;
			}
		}

		Sanitize(c);
		Settings = c;
	}

	void SaveSetting(const Field& f)
	{
		switch (f.Type)
		{
		case Kind::Bool:
			cp::Config::SetBool(f.Section, f.Key, Member<bool>(Settings, f));
			break;
		case Kind::Int:
			cp::Config::SetInt(f.Section, f.Key, Member<int>(Settings, f));
			break;
		case Kind::Float:
			cp::Config::SetFloat(f.Section, f.Key, Member<float>(Settings, f));
			break;
		case Kind::String:
			cp::Config::SetString(f.Section, f.Key, Member<std::string>(Settings, f).c_str());
			break;
		}
	}

	void SaveAll()
	{
		for (auto& f : Fields)
		{
			SaveSetting(f);
		}
	}

	std::wstring Widen(const char* text)
	{
		wchar_t buffer[256];
		MultiByteToWideChar(CP_UTF8, 0, text, -1, buffer, 256);

		return buffer;
	}

	bool On(bool part)
	{
		return Settings.Enabled && part;
	}

	volatile LONG LogBudget = 400;

	// Damage, life and state lines, LogLines of them (refilled when the panel changes a setting)
#define DLOG(...) do { if (Settings.LogDamage && InterlockedDecrement(&LogBudget) >= 0) cp::Log(__VA_ARGS__); } while (0)

	bool BytesAre(uintptr_t address, const uint8_t* bytes, size_t size)
	{
		__try
		{
			return memcmp(reinterpret_cast<const void*>(address), bytes, size) == 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	// Copies the replaced instructions (position independent at every site used) to an executable block followed by a
	// jump back, then jumps from the site to the hook. Returns the block, nullptr if refused.
	void* InlineHook(uintptr_t address, std::initializer_list<uint8_t> bytes, const void* hook)
	{
		size_t size = bytes.size();
		auto* trampoline = static_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));

		if (!trampoline)
		{
			return nullptr;
		}

		memcpy(trampoline, bytes.begin(), size);
		trampoline[size] = 0xE9;
		*reinterpret_cast<int32_t*>(trampoline + size + 1) = static_cast<int32_t>(address + size - reinterpret_cast<uintptr_t>(trampoline + size + 5));

		if (!cp::Patch::Jump(address, size, hook, bytes))
		{
			VirtualFree(trampoline, 0, MEM_RELEASE);

			return nullptr;
		}

		return trampoline;
	}

	bool SlotHook(uintptr_t slot, uint32_t original, const void* hook)
	{
		uint32_t value = reinterpret_cast<uint32_t>(hook);

		return cp::Patch::Bytes(slot, { static_cast<uint8_t>(original), static_cast<uint8_t>(original >> 8), static_cast<uint8_t>(original >> 16), static_cast<uint8_t>(original >> 24) },
			{ static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 24) });
	}

	// ------------------------------------------------------------------ counters (panel)

	volatile LONG CountCompute = 0;
	volatile LONG CountLookupScaled = 0;
	volatile LONG CountRegenBlocked = 0;
	volatile LONG CountSlowBlocked = 0;
	volatile LONG CountParryOk = 0;
	volatile LONG CountParryEarly = 0;
	volatile LONG CountBlockDenied = 0;
	volatile LONG CountGuardBreaks = 0;
	volatile LONG CountFinishers = 0;
	volatile LONG CountNpcBlocks = 0;

	// ------------------------------------------------------------------ lethal damage

	using ComputeFunc = int(__thiscall*)(void*, uint8_t*, uint8_t*, char*, int*, int);
	using LookupFunc = int(__thiscall*)(void*, unsigned, int, int, int, int, void*);
	ComputeFunc ComputeOriginal = reinterpret_cast<ComputeFunc>(0x173E7C0);
	LookupFunc LookupOriginal = nullptr;
	volatile float DamageScale = 1.0f;
	volatile bool InCompute = false;

	int ScaleDamage(int damage, float mult)
	{
		if (damage <= 0 || mult == 1.0f)
		{
			return damage;
		}

		double scaled = static_cast<double>(damage) * mult + 0.5;

		return static_cast<int>(scaled < 1 ? 1 : scaled > 30000 ? 30000 : scaled);
	}

	void LearnKillState();

	int __fastcall ComputeHook(void* self, void*, uint8_t* event, uint8_t* target, char* killed, int* life, int flag)
	{
		InterlockedIncrement(&CountCompute);

		if (!On(Settings.Lethal) || !event || !target)
		{
			return ComputeOriginal(self, event, target, killed, life, flag);
		}

		int targetType = *reinterpret_cast<int*>(target + 0x9C) & 7;
		bool ranged = (event[0x1C] & 0x20) != 0;
		float mult = (targetType == 1 ? Settings.PlayerDamageMult : Settings.NPCDamageMult) * (ranged ? Settings.RangedDamageMult : 1.0f);
		int* damage = reinterpret_cast<int*>(event + 0x0C);
		int saved = *damage;
		*damage = ScaleDamage(saved, mult);
		DamageScale = mult;
		InCompute = true;
		int result = ComputeOriginal(self, event, target, killed, life, flag);
		InCompute = false;
		*damage = saved;

		if (targetType == 2 && killed && *killed && *reinterpret_cast<int*>(event + 0x20) == 5)
		{
			LearnKillState();
		}

		DLOG("Damage to %s, kind %d, ranged %d: %d x%.2f -> life %d, killed %d", targetType == 1 ? "player" : targetType == 2 ? "NPC" : "other",
			*reinterpret_cast<int*>(event + 0x20), ranged, saved, mult, life ? *life : -999, killed ? *killed : -1);

		return result;
	}

	int __fastcall LookupHook(void* self, void*, unsigned a2, int a3, int a4, int a5, int a6, void* a7)
	{
		int result = LookupOriginal(self, a2, a3, a4, a5, a6, a7);

		if (InCompute && result > 0)
		{
			result = ScaleDamage(result, DamageScale);
			InterlockedIncrement(&CountLookupScaled);
		}

		return result;
	}

	using SetLifeFunc = int(__thiscall*)(void*, int);
	SetLifeFunc PlayerSetLifeOriginal = reinterpret_cast<SetLifeFunc>(0x115ACC0);

	int __fastcall PlayerSetLifeHook(void* self, void*, int newLife)
	{
		int old = *reinterpret_cast<int16_t*>(static_cast<uint8_t*>(self) + 0x5C);
		int max = *reinterpret_cast<int16_t*>(static_cast<uint8_t*>(self) + 0x5E);

		// Partial increases are regeneration, full refills stay
		if (On(Settings.NoPlayerRegen) && old > 0 && newLife > old && newLife < max)
		{
			InterlockedIncrement(&CountRegenBlocked);
			newLife = old;
		}

		return PlayerSetLifeOriginal(self, newLife);
	}

	// ------------------------------------------------------------------ aggression

	using AttackDelayFunc = double(__thiscall*)(void*, int, int, int);
	using DecisionDelayFunc = double(__thiscall*)(void*);
	AttackDelayFunc AttackDelayOriginal = nullptr;
	DecisionDelayFunc DecisionDelayOriginal = nullptr;

	double __fastcall AttackDelayHook(void* self, void*, int a, int b, int c)
	{
		double delay = AttackDelayOriginal(self, a, b, c);

		return On(Settings.Aggro) ? delay * Settings.AttackDelayScale : delay;
	}

	double __fastcall DecisionDelayHook(void* self, void*)
	{
		double delay = DecisionDelayOriginal(self);

		return On(Settings.Aggro) ? delay * Settings.DecisionDelayScale : delay;
	}

	// ------------------------------------------------------------------ slow motion

	using GetModifierFunc = int(__cdecl*)(int, void*, int, int);
	GetModifierFunc GetModifierOriginal = nullptr;

	int __cdecl GetModifierHook(int out, void* entity, int a3, int accessor)
	{
		if (accessor == 0x17FCCB0 && On(Settings.NoSlowMo) && entity)
		{
			InterlockedIncrement(&CountSlowBlocked);
			entity = nullptr;
		}

		return GetModifierOriginal(out, entity, a3, accessor);
	}
}

// ------------------------------------------------------------------ chain kills (inline assembly names globals only)

// 0 the game's, 1 never active, 2 never active except the double counter check and the streak bookkeeping
static volatile int CombatStreakMode = 0;

// Reached by the jump from 0x15C6FF0 or a direct call: [esp] = return into 0x13DBBF0 / 0x13F2940 / 0x13F2980 / 0x13F2A20,
// [esp+8] their caller's return address. Every call site is a 5 byte E8 call.
static __declspec(naked) void CombatStreakHook()
{
	__asm
	{
		mov al, byte ptr [ecx + 230h]
		test al, al
		jz done
		cmp CombatStreakMode, 0
		je done
		cmp CombatStreakMode, 2
		jne off
		push edx
		mov edx, [esp + 4]
		cmp edx, 013F29A3h // 0x13F2980 start if inactive
		je allow
		cmp edx, 013F2A43h // 0x13F2A20 stop if active
		je allow
		cmp edx, 013DBBFFh // through 0x13DBBF0
		jne second
		mov edx, [esp + 12]
		cmp edx, 018058AFh // 0x18057F0 double counter check, first call
		je allow
		cmp edx, 018059B7h // second call
		je allow
		jmp offPop
	second:
		cmp edx, 013F2962h // through 0x13F2940
		jne offPop
		mov edx, [esp + 12]
		cmp edx, 01804CBFh // 0x1804CA0 streak exit check
		je allow
	offPop:
		pop edx
	off:
		xor al, al
	done:
		ret
	allow:
		pop edx
		mov al, 1
		ret
	}
}

namespace
{
	void ApplyStreak()
	{
		CombatStreakMode = On(Settings.NoChainKills) ? (Settings.DoubleCounters ? 2 : 1) : 0;
	}

	// ------------------------------------------------------------------ parry window

	using CounterInputFunc = BOOL(__thiscall*)(void*);
	CounterInputFunc CounterInputOriginal = reinterpret_cast<CounterInputFunc>(0x17FCAD0);

	int ParryCheckImpl(void* self, uint8_t* event)
	{
		BOOL result = CounterInputOriginal(self);

		if (!result || !On(Settings.Parry) || !event)
		{
			return result;
		}

		float timeToImpact = -1.0f;

		__try
		{
			timeToImpact = *reinterpret_cast<float*>(event + 0x5C);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return result;
		}

		bool inside = timeToImpact <= Settings.ParryWindow;
		InterlockedIncrement(inside ? &CountParryOk : &CountParryEarly);
		DLOG("Parry: %.3f s before impact, window %.2f -> %s%s", timeToImpact, Settings.ParryWindow, inside ? "counter" : "too early, the hit lands",
			Settings.ParryLogOnly ? " (log only)" : "");

		if (Settings.ParryLogOnly)
		{
			return result;
		}

		return inside ? result : FALSE;
	}
}

static int __cdecl CombatParryCheck(void* self, uint8_t* event)
{
	return ParryCheckImpl(self, event);
}

// Replaces the call at 0x1862601, edi = the FightDamageEvent there
static __declspec(naked) void CombatCounterInputHook()
{
	__asm
	{
		push edi
		push ecx
		call CombatParryCheck
		add esp, 8
		ret
	}
}

namespace
{
	// ------------------------------------------------------------------ no normal block, guards defend more

	using DefenceEvalFunc = int(__fastcall*)(void*, void*, uint8_t*);
	using IntentFunc = uint8_t*(__thiscall*)(void*);
	using NoCounterFunc = char(__cdecl*)(uintptr_t, uintptr_t);
	using ComboLengthFunc = int(__thiscall*)(void*, int, char);
	DefenceEvalFunc DefenceEvalOriginal = nullptr;
	IntentFunc Intent = reinterpret_cast<IntentFunc>(0x1D42020);
	NoCounterFunc NoCounter = reinterpret_cast<NoCounterFunc>(0x1711500);
	ComboLengthFunc ComboLength = reinterpret_cast<ComboLengthFunc>(0x184B2C0);

	// *(*(entity+0x108)+4), entity = fight[0]
	uintptr_t HumanOf(void* fight)
	{
		__try
		{
			uintptr_t entity = *static_cast<uintptr_t*>(fight);

			if (!entity)
			{
				return 0;
			}

			uintptr_t p = *reinterpret_cast<uintptr_t*>(entity + 0x108);

			return p ? *reinterpret_cast<uintptr_t*>(p + 4) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	bool IsPlayerHuman(uintptr_t human)
	{
		__try
		{
			return human && (*reinterpret_cast<uint32_t*>(human + 0x9C) & 7) == 1;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	uintptr_t AttackerOf(uint8_t* event)
	{
		uintptr_t* h = *reinterpret_cast<uintptr_t**>(event + 0x58);

		return h ? ((static_cast<int32_t>(h[2]) >> 31) & h[0]) : 0;
	}

	volatile DWORD LockUntil = 0;

	void ConsumePress(void* self)
	{
		__try
		{
			Intent(self)[0xC28] = 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}
	}

	bool LockedOut()
	{
		return Settings.ParryMissLockout > 0 && static_cast<int>(LockUntil - GetTickCount()) > 0;
	}

	void StartLockout()
	{
		if (On(Settings.Parry) && Settings.ParryMissLockout > 0)
		{
			LockUntil = GetTickCount() + static_cast<DWORD>(Settings.ParryMissLockout * 1000.0f);
		}
	}

	uint32_t RandomState = 0x9E3779B9;

	float Random01()
	{
		RandomState ^= RandomState << 13;
		RandomState ^= RandomState >> 17;
		RandomState ^= RandomState << 5;

		return (RandomState >> 8) * (1.0f / 16777216.0f);
	}

	// The game's one-on-one duelists defend the late hits of a combo (StreakAttackCount >= combo length - 1): every NPC hit
	// by the player gets that rule, with a chance per hit
	uint8_t* LastEvent = nullptr;
	DWORD LastEventTime = 0;
	int LastEventResult = 3;

	int NpcLateComboBlock(void* self, uint8_t* event)
	{
		if (!On(Settings.GuardDefense) || !Settings.LateComboBlock || Settings.BlockChance <= 0)
		{
			return 3;
		}

		int streak = 0;
		int weaponType = 0;
		bool openDefence = false;
		bool defenceless = false;
		uintptr_t attackerHuman = 0;

		__try
		{
			openDefence = event[0x143] != 0;
			streak = event[0x149];
			weaponType = *reinterpret_cast<int*>(event + 0x10);
			defenceless = *(static_cast<uint8_t*>(self) + 0xDD0) != 0;
			uintptr_t attacker = AttackerOf(event);

			if (attacker)
			{
				uintptr_t p = *reinterpret_cast<uintptr_t*>(attacker + 0x108);

				if (p)
				{
					attackerHuman = *reinterpret_cast<uintptr_t*>(p + 4);
				}
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 3;
		}

		if (openDefence || defenceless || !IsPlayerHuman(attackerHuman))
		{
			return 3;
		}

		int length = 0;

		__try
		{
			length = ComboLength(self, weaponType, 1) - 1;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 3;
		}

		if (length <= 0 || streak < length - Settings.BlockEarlier)
		{
			return 3;
		}

		// One roll per hit, the evaluation runs more than once for the same damage event
		if (event == LastEvent && GetTickCount() - LastEventTime < 1500)
		{
			return LastEventResult;
		}

		int result = Random01() < Settings.BlockChance ? 2 : 3;
		LastEvent = event;
		LastEventTime = GetTickCount();
		LastEventResult = result;

		if (result == 2)
		{
			InterlockedIncrement(&CountNpcBlocks);
		}

		return result;
	}

	int __fastcall DefenceEvalHook(void* self, void*, uint8_t* event)
	{
		int result = DefenceEvalOriginal(self, nullptr, event);

		if (!event || !Settings.Enabled)
		{
			return result;
		}

		uintptr_t human = HumanOf(self);

		if (!IsPlayerHuman(human))
		{
			return result == 3 ? NpcLateComboBlock(self, event) : result;
		}

		if (result != 2)
		{
			return result;
		}

		BOOL pressed = CounterInputOriginal(self);

		// A press during the lockout after a missed parry does nothing, the hit lands
		if (pressed && On(Settings.Parry) && LockedOut())
		{
			ConsumePress(self);

			return 3;
		}

		if (!On(Settings.BlockDisable))
		{
			return result;
		}

		float timeToImpact = -1.0f;
		bool onlyStun = false;
		bool uncounterable = false;

		__try
		{
			timeToImpact = *reinterpret_cast<float*>(event + 0x5C);
			onlyStun = event[0x147] != 0;

			if (pressed && !onlyStun)
			{
				uncounterable = NoCounter(AttackerOf(event), human) != 0;
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return result;
		}

		bool inWindow = !On(Settings.Parry) || Settings.ParryLogOnly || timeToImpact <= Settings.ParryWindow;

		if (pressed && !onlyStun && !uncounterable && inWindow)
		{
			return result;
		}

		if (pressed)
		{
			ConsumePress(self);
			StartLockout();
		}

		InterlockedIncrement(&CountBlockDenied);

		return 3;
	}

	using DefencelessFunc = void(__fastcall*)(void*, void*, float);
	DefencelessFunc DefencelessOriginal = nullptr;

	void __fastcall DefencelessHook(void* fight, void*, float seconds)
	{
		if (On(Settings.GuardDefense) && !IsPlayerHuman(HumanOf(fight)))
		{
			seconds *= Settings.DefenselessScale;
		}

		DefencelessOriginal(fight, nullptr, seconds);
	}

	using EventCounterFunc = int(__fastcall*)(void*, void*, uint8_t*);
	EventCounterFunc EventCounterOriginal = nullptr;

	// Counters from threat events (shots) never reach the defence evaluation: the press must be at most RangedWindow old
	int __fastcall EventCounterHook(void* self, void*, uint8_t* event)
	{
		int result = EventCounterOriginal(self, nullptr, event);

		if (result != 2 || !On(Settings.Parry) || Settings.ParryLogOnly || !IsPlayerHuman(HumanOf(self)))
		{
			return result;
		}

		double age = -1;

		__try
		{
			uint8_t* intent = Intent(self);
			unsigned long long start = *reinterpret_cast<unsigned long long*>(intent + 0xC10);
			unsigned long long now = **reinterpret_cast<unsigned long long**>(intent + 0xC2C);
			age = now >= start ? static_cast<double>(now - start) / 30000.0 : 0.0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return result;
		}

		bool locked = LockedOut();

		if (!locked && age <= Settings.RangedWindow)
		{
			return result;
		}

		ConsumePress(self);

		if (!locked)
		{
			StartLockout();
		}

		return 3;
	}

	// ------------------------------------------------------------------ state speeds (guard break, finishers)

	using AnimOfFunc = void*(__thiscall*)(void*);
	using GetRateFunc = float(__thiscall*)(void*, int, int);
	using SetRateFunc = void(__thiscall*)(void*, float, int, int, int);
	using SetModeFunc = void(__thiscall*)(void*, int, int, int);
	AnimOfFunc AnimOf = reinterpret_cast<AnimOfFunc>(0x5FC110);
	GetRateFunc GetRate = reinterpret_cast<GetRateFunc>(0x667540);
	SetRateFunc SetRateRaw = reinterpret_cast<SetRateFunc>(0x6528B0);
	SetModeFunc SetMode = reinterpret_cast<SetModeFunc>(0x652A40);

	void SetRate(void* anim, float rate)
	{
		SetRateRaw(anim, rate, 0, 0, 0);
		SetMode(anim, 2, 0, 0);
	}

	struct Scaled
	{
		void* Anim;
		float Base;
		float Set;
		uintptr_t VictimEntity;
		DWORD Until;
	};

	Scaled ScaledAnims[8];

	// Finisher states learned from real kills (Learned.ini [KillStates]) and ExtraStates
	bool KillState[700];

	// 1 guard break, 2 finisher, 4 counter follow-up, all player only
	int StateKind(int state)
	{
		if ((state >= 190 && state <= 197) || state == 535)
		{
			return 1;
		}

		if (state == 283)
		{
			return 2;
		}

		if (state == 285 || state == 286 || state == 297)
		{
			return 4;
		}

		return state > 0 && state < 700 && KillState[state] ? 2 : 0;
	}

	// Fight move states only (186..457), not guard break, the counter pose chain (268-281) or 283
	bool KillLearnable(int state)
	{
		if (state < 186 || state > 457)
		{
			return false;
		}

		if ((state >= 190 && state <= 197) || state == 535 || (state >= 268 && state <= 281) || state == 283)
		{
			return false;
		}

		return !KillState[state];
	}

	Scaled* FindScaled(void* anim)
	{
		for (auto& scaled : ScaledAnims)
		{
			if (scaled.Anim == anim)
			{
				return &scaled;
			}
		}

		return nullptr;
	}

	bool AnimOfEntity(uintptr_t entity, void** anim, bool* player)
	{
		__try
		{
			if (!entity)
			{
				return false;
			}

			void* p = *reinterpret_cast<void**>(entity + 0x108);

			if (!p)
			{
				return false;
			}

			uintptr_t human = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(p) + 4);
			*player = human && (*reinterpret_cast<uint32_t*>(human + 0x9C) & 7) == 1;
			*anim = AnimOf(p);

			return *anim != nullptr;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	uintptr_t EntityOf(void* fight)
	{
		__try
		{
			return *static_cast<uintptr_t*>(fight);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	uintptr_t HandleEntity(void* fight, int offset)
	{
		__try
		{
			uintptr_t* h = *reinterpret_cast<uintptr_t**>(reinterpret_cast<uintptr_t>(fight) + offset);

			return h ? ((static_cast<int32_t>(h[2]) >> 31) & h[0]) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	void* FightOfChart(void* chart)
	{
		__try
		{
			return *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(chart) + 0x74);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return nullptr;
		}
	}

	uintptr_t HumanOfEntity(uintptr_t entity)
	{
		__try
		{
			void* p = *reinterpret_cast<void**>(entity + 0x108);

			return p ? *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(p) + 4) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	// Scales `anim` by speed on top of the rate the state just set; victimEntity != 0 marks a victim
	Scaled* ScaleAnim(void* anim, float speed, uintptr_t victimEntity, float* from)
	{
		float current = GetRate(anim, 0, 0);
		Scaled* scaled = FindScaled(anim);

		if (!scaled)
		{
			for (auto& s : ScaledAnims)
			{
				if (!s.Anim)
				{
					scaled = &s;

					break;
				}
			}

			if (!scaled)
			{
				return nullptr;
			}

			scaled->Anim = anim;
			scaled->Base = current;
		}
		else if (current != scaled->Set)
		{
			// The state set its own rate: scale that one
			scaled->Base = current;
		}

		scaled->Set = scaled->Base * speed;
		scaled->VictimEntity = victimEntity;
		scaled->Until = victimEntity ? GetTickCount() + 3000 : 0;
		SetRate(anim, scaled->Set);
		*from = scaled->Base;

		return scaled;
	}

	int LastState = -1;
	volatile DWORD LastStateTime = 0;

	// Player states being entered: enters nest, the victim's own enter can run inside the player's
	struct PlayerEnter
	{
		int State;
		void* Anim;
		void* Fight;
	};

	PlayerEnter PlayerStack[16];
	int PlayerDepth = 0;

	// The paired victim of a scaled finisher or counter follow-up: its own state enters within 3 s get the same rate
	struct PendingVictim
	{
		uintptr_t Human;
		float Speed;
		DWORD Until;
	};

	PendingVictim PendingVictims[4];

	float SpeedForKind(int kind)
	{
		if (kind == 1)
		{
			return Settings.GuardBreak ? Settings.GuardBreakSpeed : 1.0f;
		}

		if (kind == 4)
		{
			return Settings.GuardBreak ? (Settings.CounterBreakSpeed > 0 ? Settings.CounterBreakSpeed : Settings.GuardBreakSpeed) : 1.0f;
		}

		if (kind == 2)
		{
			return Settings.Finishers ? Settings.FinisherSpeed : 1.0f;
		}

		return 1.0f;
	}

	void EnterBeforeImpl(void* chart, int state)
	{
		void* fight = FightOfChart(chart);
		void* anim = nullptr;
		bool player = false;

		if (!fight || !AnimOfEntity(EntityOf(fight), &anim, &player))
		{
			return;
		}

		if (player)
		{
			if (PlayerDepth < 16)
			{
				PlayerStack[PlayerDepth] = { state, anim, fight };
			}

			PlayerDepth++;
			LastStateTime = GetTickCount();

			if (Settings.LogStates && state != LastState)
			{
				cp::Log("State %d (player)", state);
			}

			LastState = state;

			// The paired victim is registered before the enter runs, the game tells the victim inside it
			int kind = StateKind(state);

			if (Settings.Enabled && (kind == 2 || kind == 4) && (kind == 4 || Settings.FinisherSyncVictim))
			{
				float speed = SpeedForKind(kind);
				uintptr_t victim = HandleEntity(fight, state == 285 ? 0x7DC : 0x1B8);

				if (speed != 1.0f && victim && victim != HumanOfEntity(EntityOf(fight)))
				{
					PendingVictim* pending = &PendingVictims[0];

					for (auto& p : PendingVictims)
					{
						if (p.Human == victim || static_cast<int>(GetTickCount() - p.Until) > 0)
						{
							pending = &p;

							break;
						}
					}

					*pending = { victim, speed, GetTickCount() + 3000 };
				}
			}
		}

		Scaled* scaled = FindScaled(anim);

		if (!scaled)
		{
			return;
		}

		bool leave = scaled->VictimEntity ? static_cast<int>(GetTickCount() - scaled->Until) > 0 : (player && StateKind(state) == 0);

		// Leaving the scaled move: the rate goes back before the new state sets up
		if (leave)
		{
			__try
			{
				if (GetRate(anim, 0, 0) == scaled->Set)
				{
					SetRate(anim, scaled->Base);
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}

			scaled->Anim = nullptr;
		}
	}

	void EnterAfterImpl(void* chart, int state)
	{
		void* fight = FightOfChart(chart);
		void* anim = nullptr;
		bool player = false;

		if (!fight)
		{
			return;
		}

		uintptr_t entity = EntityOf(fight);

		if (!AnimOfEntity(entity, &anim, &player))
		{
			return;
		}

		if (player && PlayerDepth > 0)
		{
			PlayerDepth--;
		}

		if (!Settings.Enabled)
		{
			return;
		}

		__try
		{
			float from = 0.0f;

			if (!player)
			{
				uintptr_t human = HumanOfEntity(entity);

				for (auto& pending : PendingVictims)
				{
					if (!pending.Human || pending.Human != human || static_cast<int>(GetTickCount() - pending.Until) > 0)
					{
						continue;
					}

					Scaled* scaled = ScaleAnim(anim, pending.Speed, entity, &from);

					if (scaled)
					{
						scaled->Until = pending.Until;
					}

					return;
				}

				return;
			}

			int kind = StateKind(state);
			float speed = kind ? SpeedForKind(kind) : 1.0f;

			if (speed == 1.0f || !ScaleAnim(anim, speed, 0, &from))
			{
				return;
			}

			InterlockedIncrement(kind == 2 ? &CountFinishers : &CountGuardBreaks);
			DLOG("%s state %d rate %.2f -> %.2f", kind == 1 ? "Guard break" : kind == 2 ? "Finisher" : "Counter break", state, from, from * speed);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			cp::LogWarning("State speed faulted (state %d)", state);
		}
	}

	// ------------------------------------------------------------------ learned states and animations

	std::wstring LearnedPath;
	int LearnedAnim[2][32]; // [0] = state 285, [1] = 297, by move type

	int MoveTypeOf(void* fight)
	{
		__try
		{
			return *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(fight) + 0x1D8);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return -1;
		}
	}

	void LoadLearned()
	{
		const wchar_t* path = LearnedPath.c_str();

		for (int k = 0; k < 2; k++)
		{
			for (int t = 0; t < 32; t++)
			{
				char key[16];
				sprintf_s(key, "s%d_t%d", k ? 297 : 285, t);
				LearnedAnim[k][t] = GetPrivateProfileIntW(L"CounterAnim", Widen(key).c_str(), 0, path);
			}
		}

		memset(KillState, 0, sizeof(KillState));

		for (int state = 170; state < 700; state++)
		{
			char key[16];
			sprintf_s(key, "s%d", state);

			if (GetPrivateProfileIntW(L"KillStates", Widen(key).c_str(), 0, path))
			{
				KillState[state] = true;
			}
		}

		std::string extra = Settings.ExtraStates;
		char* context = nullptr;

		for (char* token = strtok_s(extra.data(), " ,;", &context); token; token = strtok_s(nullptr, " ,;", &context))
		{
			int state = atoi(token);

			if (state > 0 && state < 700)
			{
				KillState[state] = true;
			}
		}
	}

	// An NPC died from kill move damage (DamageEvent +0x20 == 5) right after a player state: seen twice, that state is a
	// finisher
	void LearnKillState()
	{
		int state = LastState;

		if (!On(Settings.Finishers) || GetTickCount() - LastStateTime > 2500 || !KillLearnable(state))
		{
			return;
		}

		const wchar_t* path = LearnedPath.c_str();
		char key[16];
		char value[16];
		sprintf_s(key, "s%d", state);
		int seen = GetPrivateProfileIntW(L"KillCandidates", Widen(key).c_str(), 0, path) + 1;
		sprintf_s(value, "%d", seen);
		WritePrivateProfileStringW(L"KillCandidates", Widen(key).c_str(), Widen(value).c_str(), path);

		if (seen < 2)
		{
			return;
		}

		KillState[state] = true;
		WritePrivateProfileStringW(L"KillStates", Widen(key).c_str(), L"1", path);
		cp::Log("Finisher state learned: %d", state);
	}

	using AnimPlayFunc = void(__fastcall*)(void*, void*, int, int, int, int, int);
	AnimPlayFunc AnimPlayOriginal = nullptr;

	void __fastcall AnimPlayHook(void* anim, void*, int id, int a3, int a4, int a5, int a6)
	{
		if (PlayerDepth > 0 && PlayerDepth <= 16)
		{
			PlayerEnter& enter = PlayerStack[PlayerDepth - 1];
			int state = enter.State;

			if (anim == enter.Anim)
			{
				if (state == 285 || state == 297)
				{
					int k = state == 297;
					int type = MoveTypeOf(enter.Fight);

					if (type >= 0 && type < 32 && id && LearnedAnim[k][type] != id)
					{
						char key[16];
						char value[16];
						LearnedAnim[k][type] = id;
						sprintf_s(key, "s%d_t%d", state, type);
						sprintf_s(value, "%d", id);
						WritePrivateProfileStringW(L"CounterAnim", Widen(key).c_str(), Widen(value).c_str(), LearnedPath.c_str());
					}
				}
				else if (state == 192 && On(Settings.GuardBreak) && Settings.UseCounterAnim)
				{
					int k = Settings.CounterAnimState == 285 ? 0 : 1;
					int type = MoveTypeOf(enter.Fight);
					int learned = 0;

					if (type >= 0 && type < 32)
					{
						learned = LearnedAnim[k][type] ? LearnedAnim[k][type] : LearnedAnim[1 - k][type];
					}

					if (learned)
					{
						id = learned;
					}
				}
			}
		}

		AnimPlayOriginal(anim, nullptr, id, a3, a4, a5, a6);
	}
}

static void* CombatEnterOriginal = nullptr;

static void __cdecl CombatEnterBefore(void* chart, int state)
{
	EnterBeforeImpl(chart, state);
}

static void __cdecl CombatEnterAfter(void* chart, int state)
{
	EnterAfterImpl(chart, state);
}

// 0x1D5E6E0 thiscall(chart, u16 state) retn 4. Some state handlers read edi from the caller, edi is left alone.
static __declspec(naked) void CombatEnterHook()
{
	__asm
	{
		push ecx
		movzx eax, word ptr [esp + 8]
		push eax
		push ecx
		call CombatEnterBefore
		add esp, 8
		mov ecx, [esp]
		push dword ptr [esp + 8]
		call dword ptr [CombatEnterOriginal]
		pop ecx
		movzx eax, word ptr [esp + 4]
		push eax
		push ecx
		call CombatEnterAfter
		add esp, 8
		ret 4
	}
}

namespace
{
	// ------------------------------------------------------------------ FightSettings

	struct FightField
	{
		int Offset;
		int Size;
	};

	enum
	{
		TotalFighters,
		PlayerInner,
		NpcInner,
		NpcCombos,
		DoubleCombo,
		DoubleInitial,
		DoubleEvery,
		KillCamMin,
		SpecialCameras,
		FightFieldCount,
	};

	const FightField FightFields[FightFieldCount] =
	{
		{ 0x498, 4 }, // TotalMaxFightersInPlayerInnerANDOuterRing
		{ 0x49C, 4 }, // MaxFightersInPlayerInnerRing
		{ 0x4A0, 4 }, // MaxFightersInNPCsInnerRing
		{ 0x7E1, 1 }, // EnableNPCCombos
		{ 0x7D3, 1 }, // EnableDoubleComboKills
		{ 0x7D6, 1 }, // NumKillStreaksForInitialDoubleCounter
		{ 0x7D7, 1 }, // NumKillStreaksForDoubleCounter
		{ 0x7AB, 1 }, // MinTargetsForKillCam
		{ 0x7CA, 1 }, // DisableSpecialCameras
	};

	uint8_t* FightSettingsSeen = nullptr;
	uint32_t FightOriginal[FightFieldCount];

	uint32_t ReadField(uint8_t* fs, const FightField& f)
	{
		return f.Size == 4 ? *reinterpret_cast<uint32_t*>(fs + f.Offset) : fs[f.Offset];
	}

	void WriteField(uint8_t* fs, const FightField& f, uint32_t value)
	{
		if (f.Size == 4)
		{
			*reinterpret_cast<uint32_t*>(fs + f.Offset) = value;
		}
		else
		{
			fs[f.Offset] = static_cast<uint8_t>(value);
		}
	}

	void ApplyFightSettings()
	{
		__try
		{
			uint8_t* manager = *reinterpret_cast<uint8_t**>(0x4DE6D48);
			uint8_t* fs = manager ? *reinterpret_cast<uint8_t**>(manager + 0x834) : nullptr;

			if (!fs)
			{
				return;
			}

			if (fs != FightSettingsSeen)
			{
				FightSettingsSeen = fs;

				for (int i = 0; i < FightFieldCount; i++)
				{
					FightOriginal[i] = ReadField(fs, FightFields[i]);
				}
			}

			uint32_t want[FightFieldCount];
			memcpy(want, FightOriginal, sizeof(want));

			if (On(Settings.Aggro))
			{
				if (Settings.TotalMaxFighters > 0)
				{
					want[TotalFighters] = Settings.TotalMaxFighters;
				}

				if (Settings.MaxFightersPlayerInner > 0)
				{
					want[PlayerInner] = Settings.MaxFightersPlayerInner;
				}

				if (Settings.MaxFightersNPCInner > 0)
				{
					want[NpcInner] = Settings.MaxFightersNPCInner;
				}

				if (Settings.NPCCombos >= 0)
				{
					want[NpcCombos] = Settings.NPCCombos ? 1 : 0;
				}
			}

			if (Settings.Enabled && !Settings.DoubleCounters)
			{
				want[DoubleCombo] = 0;
			}

			// 0x18057F0 divides by these, never 0
			if (Settings.Enabled && Settings.DoubleCounters)
			{
				if (Settings.DCInitialEvery > 0)
				{
					want[DoubleInitial] = Settings.DCInitialEvery > 255 ? 255 : Settings.DCInitialEvery;
				}

				if (Settings.DCEvery > 0)
				{
					want[DoubleEvery] = Settings.DCEvery > 255 ? 255 : Settings.DCEvery;
				}
			}

			if (On(Settings.NoKillCam))
			{
				want[KillCamMin] = 255;
				want[SpecialCameras] = 1;
			}

			for (int i = 0; i < FightFieldCount; i++)
			{
				if (ReadField(fs, FightFields[i]) != want[i])
				{
					WriteField(fs, FightFields[i], want[i]);
				}
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			FightSettingsSeen = nullptr;
		}
	}

	volatile LONG LastApply = 0;

	// Any Human update, twice a second
	void __cdecl Pump(uint32_t)
	{
		LONG now = static_cast<LONG>(GetTickCount());
		LONG last = LastApply;

		if (now - last < 500 || InterlockedCompareExchange(&LastApply, now, last) != last)
		{
			return;
		}

		ApplyStreak();
		ApplyFightSettings();
	}

	// ------------------------------------------------------------------ presets

	std::filesystem::path PresetDirectory()
	{
		return cp::GetDirectory() / "data" / "Combat" / "Presets";
	}

	std::vector<std::string> PresetNames;
	int PresetSelected = -1;
	char PresetDescription[200] = "";
	char PresetNew[64] = "";
	char Note[160] = "";
	DWORD NoteTime = 0;

	void ScanPresets()
	{
		PresetNames.clear();
		std::error_code error;

		for (const auto& entry : std::filesystem::directory_iterator(PresetDirectory(), error))
		{
			if (entry.is_regular_file() && _wcsicmp(entry.path().extension().c_str(), L".ini") == 0)
			{
				auto name = entry.path().stem().u8string();
			}
		}
	}

	std::wstring PresetPath(const std::string& name)
	{
		return (PresetDirectory() / std::u8string(reinterpret_cast<const char8_t*>(name.c_str()), name.size())).wstring() + L".ini";
	}

	void ReadPresetDescription()
	{
		PresetDescription[0] = 0;

		if (PresetSelected >= 0 && PresetSelected < static_cast<int>(PresetNames.size()))
		{
			wchar_t text[200];
			GetPrivateProfileStringW(L"Preset", L"Description", L"", text, 200, PresetPath(PresetNames[PresetSelected]).c_str());
			WideCharToMultiByte(CP_UTF8, 0, text, -1, PresetDescription, sizeof(PresetDescription), nullptr, nullptr);
		}
	}

	// Keys a preset leaves out keep their value; inline comments are cut
	void LoadPreset(const std::string& name)
	{
		std::wstring path = PresetPath(name);

		for (auto& f : Fields)
		{
			wchar_t text[256];
			GetPrivateProfileStringW(Widen(f.Section).c_str(), Widen(f.Key).c_str(), L"\x01", text, 256, path.c_str());

			if (text[0] == 1 && !text[1])
			{
				continue;
			}

			if (wchar_t* comment = wcschr(text, L';'))
			{
				*comment = 0;
			}

			for (size_t n = wcslen(text); n && (text[n - 1] == L' ' || text[n - 1] == L'\t'); n--)
			{
				text[n - 1] = 0;
			}

			switch (f.Type)
			{
			case Kind::Bool:
				Member<bool>(Settings, f) = _wtoi(text) != 0;
				break;
			case Kind::Int:
				Member<int>(Settings, f) = _wtoi(text);
				break;
			case Kind::Float:
				Member<float>(Settings, f) = static_cast<float>(_wtof(text));
				break;
			case Kind::String:
			{
				char value[256];
				WideCharToMultiByte(CP_UTF8, 0, text, -1, value, sizeof(value), nullptr, nullptr);
				Member<std::string>(Settings, f) = value;
				break;
			}
			}
		}

		Sanitize(Settings);
		SaveAll();
		LoadLearned();
	}

	void SavePreset(const std::string& name)
	{
		std::error_code error;
		std::filesystem::create_directories(PresetDirectory(), error);
		std::wstring path = PresetPath(name);

		for (auto& f : Fields)
		{
			char value[256];

			switch (f.Type)
			{
			case Kind::Bool:
				sprintf_s(value, "%d", Member<bool>(Settings, f) ? 1 : 0);
				break;
			case Kind::Int:
				sprintf_s(value, "%d", Member<int>(Settings, f));
				break;
			case Kind::Float:
				sprintf_s(value, "%.2f", Member<float>(Settings, f));
				break;
			case Kind::String:
				strcpy_s(value, Member<std::string>(Settings, f).c_str());
				break;
			}

			WritePrivateProfileStringW(Widen(f.Section).c_str(), Widen(f.Key).c_str(), Widen(value).c_str(), path.c_str());
		}
	}

	void SetNote(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		vsprintf_s(Note, format, args);
		va_end(args);
		NoteTime = GetTickCount();
	}

	// ------------------------------------------------------------------ panel

	const Field& FieldOf(const void* member)
	{
		size_t offset = static_cast<const uint8_t*>(member) - reinterpret_cast<const uint8_t*>(&Settings);

		for (auto& f : Fields)
		{
			if (f.Offset == offset)
			{
				return f;
			}
		}

		return Fields[0];
	}

	void Changed(const void* member)
	{
		Sanitize(Settings);
		SaveSetting(FieldOf(member));
		LogBudget = Settings.LogLines;
	}

	void Check(const char* label, bool* value, const char* tip = nullptr)
	{
		if (ImGui::Checkbox(label, value))
		{
			Changed(value);
		}

		if (tip)
		{
			cp::Gui::Tooltip(tip);
		}
	}

	void SliderF(const char* label, float* value, float min, float max, const char* format, const char* tip = nullptr)
	{
		ImGui::SetNextItemWidth(220.0f);
		ImGui::SliderFloat(label, value, min, max, format, ImGuiSliderFlags_AlwaysClamp);

		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			Changed(value);
		}

		if (tip)
		{
			cp::Gui::Tooltip(tip);
		}
	}

	void SliderI(const char* label, int* value, int min, int max, const char* format, const char* tip = nullptr)
	{
		ImGui::SetNextItemWidth(220.0f);
		ImGui::SliderInt(label, value, min, max, format, ImGuiSliderFlags_AlwaysClamp);

		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			Changed(value);
		}

		if (tip)
		{
			cp::Gui::Tooltip(tip);
		}
	}

	void RenderPresets()
	{
		const bool selected = PresetSelected >= 0 && PresetSelected < static_cast<int>(PresetNames.size());
		ImGui::SetNextItemWidth(260.0f);

		if (ImGui::BeginCombo("##preset", selected ? PresetNames[PresetSelected].c_str() : "Choose a preset"))
		{
			for (int i = 0; i < static_cast<int>(PresetNames.size()); i++)
			{
				if (ImGui::Selectable(PresetNames[i].c_str(), i == PresetSelected))
				{
					PresetSelected = i;
					ReadPresetDescription();
				}
			}

			ImGui::EndCombo();
		}

		ImGui::SameLine();
		ImGui::BeginDisabled(!selected);

		if (ImGui::Button("Load"))
		{
			LoadPreset(PresetNames[PresetSelected]);
			SetNote("Loaded the preset %s", PresetNames[PresetSelected].c_str());
		}

		ImGui::EndDisabled();

		if (selected && PresetDescription[0])
		{
			ImGui::TextWrapped("%s", PresetDescription);
		}

		ImGui::SetNextItemWidth(260.0f);
		ImGui::InputTextWithHint("##presetnew", "New preset name", PresetNew, sizeof(PresetNew));
		ImGui::SameLine();
		ImGui::BeginDisabled(!PresetNew[0]);

		if (ImGui::Button("Save as preset"))
		{
			for (char* c = PresetNew; *c; c++)
			{
				if (strchr("\\/:*?\"<>|", *c))
				{
					*c = '_';
				}
			}

			SavePreset(PresetNew);
			SetNote("Saved the preset %s", PresetNew);
			ScanPresets();
			PresetNew[0] = 0;
		}

		ImGui::EndDisabled();
	}

	void __cdecl RenderPanel(void*)
	{
		auto& s = Settings;
		Check("Enabled", &s.Enabled, "Off = every hook passes through and FightSettings go back to the game's values");
		ImGui::TextDisabled("Changes apply live.");

		if (ImGui::CollapsingHeader("Presets"))
		{
			RenderPresets();
		}

		ImGui::BeginDisabled(!s.Enabled);

		if (ImGui::CollapsingHeader("Lethal damage", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Enabled##lethal", &s.Lethal);
			ImGui::BeginDisabled(!s.Lethal);
			SliderF("Damage to the player", &s.PlayerDamageMult, 0.1f, 10.0f, "x%.2f", "Damage the player takes, melee and ranged. 1 = the game's");
			SliderF("Damage to NPCs", &s.NPCDamageMult, 0.1f, 10.0f, "x%.2f", "Damage NPCs take from anyone. 1 = the game's");
			SliderF("Ranged extra", &s.RangedDamageMult, 0.1f, 5.0f, "x%.2f", "Extra factor on top for ranged hits (pistols, muskets)");
			Check("No health regeneration", &s.NoPlayerRegen, "Blocks partial health increases of the player, full refills stay");
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Enemy aggression", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Enabled##aggro", &s.Aggro);
			ImGui::BeginDisabled(!s.Aggro);
			SliderF("Attack delay", &s.AttackDelayScale, 0.05f, 2.0f, "x%.2f", "The wait before the next attack, 0.4 = 2.5 times as often");
			SliderF("Decision delay", &s.DecisionDelayScale, 0.05f, 2.0f, "x%.2f", "The wait before the next fight decision");
			SliderI("Max fighters", &s.TotalMaxFighters, 0, 20, s.TotalMaxFighters ? "%d" : "game", "Inner and outer ring around the player, 0 = the game's");
			SliderI("Max fighters close to the player", &s.MaxFightersPlayerInner, 0, 20, s.MaxFightersPlayerInner ? "%d" : "game");
			SliderI("Max fighters close to an NPC", &s.MaxFightersNPCInner, 0, 20, s.MaxFightersNPCInner ? "%d" : "game");
			static const char* const combos[] = { "Game's", "Off", "On" };
			int combo = Clamp(s.NPCCombos + 1, 0, 2);
			ImGui::SetNextItemWidth(220.0f);

			if (ImGui::Combo("NPC combos", &combo, combos, 3))
			{
				s.NPCCombos = combo - 1;
				Changed(&s.NPCCombos);
			}

			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Parry and block", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Parry window", &s.Parry, "A counter only works when pressed close to the enemy's hit, too early and the hit lands");
			ImGui::BeginDisabled(!s.Parry);
			SliderF("Window", &s.ParryWindow, 0.05f, 1.0f, "%.2f s", "Seconds before the hit in which a counter is accepted");
			Check("Log only", &s.ParryLogOnly, "Only log the time before the hit at each counter, change nothing");
			SliderF("Ranged counter window", &s.RangedWindow, 0.05f, 1.0f, "%.2f s", "Counters of shots: the press must be at most this old");
			ImGui::EndDisabled();
			SliderF("Missed counter lockout", &s.ParryMissLockout, 0.0f, 2.0f, s.ParryMissLockout > 0 ? "%.2f s" : "off", "After a missed counter press, more presses do nothing for this long");
			Check("No normal block", &s.BlockDisable, "A counter press outside the parry window does nothing and the hit lands");
		}

		if (ImGui::CollapsingHeader("Guard break", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Enabled##guardbreak", &s.GuardBreak);
			ImGui::BeginDisabled(!s.GuardBreak);
			SliderF("Speed", &s.GuardBreakSpeed, 0.25f, 4.0f, "x%.2f", "Playback rate of the player's guard break");
			SliderF("After a counter", &s.CounterBreakSpeed, 0.0f, 4.0f, s.CounterBreakSpeed > 0 ? "x%.2f" : "same as the guard break", "The moves after a counter that are not the kill");
			Check("Use the counter's break animation", &s.UseCounterAnim, "Experimental: the normal guard break strike plays the one after a counter, learned the first time you counter and break the defence");
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Finishers", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Enabled##finishers", &s.Finishers);
			ImGui::BeginDisabled(!s.Finishers);
			SliderF("Finisher speed", &s.FinisherSpeed, 0.25f, 4.0f, "x%.2f", "Playback rate of the player's counter kills");
			Check("Victim at the same speed", &s.FinisherSyncVictim, "The guard being killed plays at the same rate, so the pair stays in sync");
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Guard defence", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("Enabled##guarddefence", &s.GuardDefense);
			ImGui::BeginDisabled(!s.GuardDefense);
			SliderF("Defenceless time", &s.DefenselessScale, 0.0f, 4.0f, "x%.2f", "The time guards cannot defend after a hit or stagger, 0.5 = they get their guard back twice as fast");
			Check("Block late combo hits", &s.LateComboBlock, "Every guard can block the late hits of a combo, like the game's duelists");
			ImGui::BeginDisabled(!s.LateComboBlock);
			SliderF("Block chance", &s.BlockChance, 0.0f, 1.0f, "%.2f");
			SliderI("Start blocking earlier by", &s.BlockEarlier, 0, 8, "%d hits");
			ImGui::EndDisabled();
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Kill streaks and counters", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("No chain kills", &s.NoChainKills, "No one-hit kills on the next enemy after a counter kill");
			Check("Double counters", &s.DoubleCounters);
			ImGui::BeginDisabled(!s.DoubleCounters);
			SliderI("First double counter after", &s.DCInitialEvery, 0, 20, s.DCInitialEvery ? "%d kills" : "game");
			SliderI("Then every", &s.DCEvery, 0, 20, s.DCEvery ? "%d kills" : "game");
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader("Slow motion and camera", ImGuiTreeNodeFlags_DefaultOpen))
		{
			Check("No counter and final kill slow motion", &s.NoSlowMo);
			Check("No kill camera", &s.NoKillCam);
		}

		ImGui::EndDisabled();

		if (ImGui::CollapsingHeader("Log and counters"))
		{
			Check("Log damage and parries", &s.LogDamage);
			SliderI("Log lines", &s.LogLines, 0, 5000, "%d", "Refilled when a setting changes");
			Check("Log the player's fight states", &s.LogStates);
			ImGui::Text("Damage computed %ld, lookups scaled %ld, regeneration blocked %ld", CountCompute, CountLookupScaled, CountRegenBlocked);
			ImGui::Text("Parries %ld, too early %ld, blocks denied %ld, NPC blocks %ld", CountParryOk, CountParryEarly, CountBlockDenied, CountNpcBlocks);
			ImGui::Text("Slow motion blocked %ld, guard breaks %ld, finishers %ld", CountSlowBlocked, CountGuardBreaks, CountFinishers);
		}

		if (Note[0] && GetTickCount() - NoteTime < 4000)
		{
			ImGui::Separator();
			ImGui::TextUnformatted(Note);
		}
	}
}

bool ModuleLoad()
{
	LoadSettings();
	LogBudget = Settings.LogLines;

	// Every engine function hooked or called (AC4BFSP.exe), checked before anything is patched
	static const struct
	{
		uintptr_t Address;
		uint8_t Bytes[8];
	} checks[] =
	{
		{ 0x199A160, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x8B, 0x45 } },
		{ 0x15D1080, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x56, 0x8B } },
		{ 0x15D1150, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x56, 0x8B } },
		{ 0x1260540, { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x0C, 0x85 } },
		{ 0x1529890, { 0x8A, 0x81, 0x30, 0x02, 0x00, 0x00, 0xC3, 0xCC } },
		{ 0x1862601, { 0xE8, 0xCA, 0xA4, 0xF9, 0xFF, 0x84, 0xC0, 0x74 } },
		{ 0x184C9D0, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x56 } },
		{ 0x1D5E6E0, { 0x55, 0x8B, 0xEC, 0x0F, 0xB7, 0x45, 0x08, 0x48 } },
		{ 0x6625D0, { 0x55, 0x8B, 0xEC, 0x8B, 0x41, 0x08, 0x3B, 0x05 } },
		{ 0x1804CD0, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x83, 0x78 } },
		{ 0x17FD410, { 0x55, 0x8B, 0xEC, 0xF3, 0x0F, 0x10, 0x45, 0x08 } },
		{ 0x17FCAD0, { 0x56, 0x8B, 0xF1, 0xE8, 0x48, 0x55, 0x54, 0x00 } },
		{ 0x1D42020, { 0x56, 0x8B, 0x71, 0x0C, 0x83, 0x7E, 0x78, 0x00 } },
		{ 0x1711500, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x56, 0x50 } },
		{ 0x184B2C0, { 0x55, 0x8B, 0xEC, 0x51, 0x80, 0x7D, 0x0C, 0x00 } },
		{ 0x5FC110, { 0x8B, 0x41, 0x04, 0x85, 0xC0, 0x74, 0x0A, 0x50 } },
		{ 0x667540, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x8B, 0x55 } },
		{ 0x6528B0, { 0x55, 0x8B, 0xEC, 0x0F, 0xB7, 0x05, 0x80, 0xA3 } },
		{ 0x652A40, { 0x55, 0x8B, 0xEC, 0x0F, 0xB7, 0x05, 0x80, 0xA3 } },
	};

	for (auto& check : checks)
	{
		if (!BytesAre(check.Address, check.Bytes, sizeof(check.Bytes)))
		{
			cp::LogError("Game code at %08X differs, not installed", static_cast<unsigned>(check.Address));

			return false;
		}
	}

	if (*reinterpret_cast<uint32_t*>(0x26EE204) != 0x173E7C0 || *reinterpret_cast<uint32_t*>(0x269BC38) != 0x115ACC0)
	{
		cp::LogError("Damage or health vtable differs, not installed");

		return false;
	}

	if (!cp::HumanUpdate::Add(Pump))
	{
		return false;
	}

	LearnedPath = (cp::GetDirectory() / "config" / "Combat.learned.ini").wstring();
	LoadLearned();
	ScanPresets();

	// From here on a refused patch turns its part off, the module stays loaded (its code is in use)
	int refused = 0;
	refused += !SlotHook(0x26EE204, 0x173E7C0, ComputeHook);
	refused += !(LookupOriginal = reinterpret_cast<LookupFunc>(InlineHook(0x199A160, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10 }, LookupHook)));
	refused += !SlotHook(0x269BC38, 0x115ACC0, PlayerSetLifeHook);
	refused += !(AttackDelayOriginal = reinterpret_cast<AttackDelayFunc>(InlineHook(0x15D1080, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 }, AttackDelayHook)));
	refused += !(DecisionDelayOriginal = reinterpret_cast<DecisionDelayFunc>(InlineHook(0x15D1150, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 }, DecisionDelayHook)));
	refused += !(GetModifierOriginal = reinterpret_cast<GetModifierFunc>(InlineHook(0x1260540, { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x0C }, GetModifierHook)));
	refused += !cp::Patch::Jump(0x1529890, 7, CombatStreakHook, { 0x8A, 0x81, 0x30, 0x02, 0x00, 0x00, 0xC3 });
	refused += !cp::Patch::Call(0x1862601, CombatCounterInputHook);
	refused += !(DefenceEvalOriginal = reinterpret_cast<DefenceEvalFunc>(InlineHook(0x184C9D0, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C }, DefenceEvalHook)));
	refused += !(CombatEnterOriginal = InlineHook(0x1D5E6E0, { 0x55, 0x8B, 0xEC, 0x0F, 0xB7, 0x45, 0x08 }, CombatEnterHook));
	refused += !(AnimPlayOriginal = reinterpret_cast<AnimPlayFunc>(InlineHook(0x6625D0, { 0x55, 0x8B, 0xEC, 0x8B, 0x41, 0x08 }, AnimPlayHook)));
	refused += !(EventCounterOriginal = reinterpret_cast<EventCounterFunc>(InlineHook(0x1804CD0, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08 }, EventCounterHook)));
	refused += !(DefencelessOriginal = reinterpret_cast<DefencelessFunc>(InlineHook(0x17FD410, { 0x55, 0x8B, 0xEC, 0xF3, 0x0F, 0x10, 0x45, 0x08 }, DefencelessHook)));

	if (refused)
	{
		cp::LogError("%d hooks refused, those parts do not apply", refused);
	}

	cp::Gui::AddPanel("Combat", RenderPanel);
	cp::Log("Installed%s", Settings.Enabled ? "" : ", off until enabled in its panel");

	return true;
}
