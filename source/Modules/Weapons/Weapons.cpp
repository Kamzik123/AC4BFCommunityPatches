// Weapons: infinite rope darts and throwing knives (optionally blowpipe darts, bullets and smoke bombs), a one-sword fight
// style and a machete style for Edward's swords, the real machete (SW_Machete) fighting with a light weapon set, and items
// given once (the one-handed officer smallsword pair, the rope dart and its pouch). Ported from the AC4Weapons ASI.
//
// Engine facts (AC4BFSP.exe, IDA):
//   0x54D4D0 cdecl() World*; 0x70E810 thiscall(World*) player entity; 0x13905A0 cdecl(Entity*) AIEntityHelper::GetHuman.
//   0x16A11F0 thiscall(Human*) -> AssassinSelectedWeapon (0 Unarmed, 2 Sword, 4 Dagger, 9 DualWield, 10 Machete).
//   0x16A1000 thiscall(Human*, WeaponType, bool force) retn 8 selects a weapon class, mapped by 0x1310B30
//     (1 -> 2 Sword, 2 -> 4, 7/8 -> 9 DualWield, 9 -> 10 Machete).
//   0x1310AA0 maps the selection back to the "fight" WeaponType: 2 -> 1, 4 -> 2, 9 -> 7, 10 -> 9.
//   0x18588C0 player fight weapon setup: fight type = 0x1310AA0(0x16A11F0(Human)); 0x1D44570(fightComp, type, hand 1) draws
//     it, then `mov [esi+1D8h], edi` at 0x1858953 stores the type, 0x18112D0 thiscall(fightComp, type) retn 4 applies it.
//   0x1D44570 thiscall(X, type, hand) retn 8 (*X = Human): the item slot of the type is 0x1801C50(type): 1/3/6/7 -> slot 3,
//     2/8 -> slot 6, 9 -> slot 7. Only type 7 also equips slot 6 in hand 2 (the left sword). So fight type 1 = Edward's
//     right sword alone with the single sword fight data, fight type 2 = his left sword alone with the "Small" set.
//   Human+0x10C interface, vtable 0x26EB840: +0x20 = 0x169F7E0 thiscall(iface, inv, WeaponType) retn 8 removes one of the
//     ammo category of the type (25 rope dart, 19/20/21 darts, 5/14/26/30/31/33 bullets); +0x8C = 0x169F9E0 ammo count;
//     +0x90 = 0x169F960 tool count (tool 4 rope dart, 7 throwing knife, 5 smoke, 16-18 darts); +0x170 = 0x169A530
//     slot / hand getter -> HandleContainer**.
//   0x13FAB80 thiscall(this, tool, deselectWhenEmpty, count) retn 0Ch uses a tool; for 7 (throwing knife) it also removes
//     the item in the EconomicSystemSettings field +0x84.
//   0x14E4E90 thiscall(InventoryRechargeableContainer) -> the container's max count (vt 0x269E140: +4 type, +8 level,
//     +0xC count); 0x11A1ED0 thiscall(container, n) sets the count (capped by 0x14E4E90).
//   EconomicSystemSettings [0x4E3C820] (vt 0x2729190): +0x40 InventoryItemList (Handle<InventoryItemSettings>*, u16 count +0x46).
//   PlayerProgressionManager [0x4DEEDDC] (vt 0x26AF650): 0x12C20A0 thiscall(PPM, HC** out) retn 4 the owner cell (+1 ref),
//     0x12E7CE0 thiscall(PPM, HC** owner) retn 4 the entity it maps to; 0x17F11E0 cdecl(item, owner, n, 1, 0, 1) inventory
//     add, 0x17F1440 cdecl(item, owner, n, 1, 0) remove; 0x116CB60 thiscall(PPM+0x214, HC* settings) the progression
//     entry (+0x10 New, +0x11 Available), as the game's ActionSetInventoryItemSettingsAvailable 0x10A84C0 does.
//   WeaponComponent vt 0x27106A8: +0x30 WeaponType, +0x38 Handle<InventoryItemSettings>. Entity components at +0x60
//     (u16 count +0x66).

#include <CommunityPatches/HumanUpdate.h>
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <mutex>

CP_MODULE("Weapons", "1.0.0", "Gameplay", "Infinite rope darts and knives, one-sword and machete fight styles, weapon items")

namespace
{
	// ------------------------------------------------------------------ addresses

	constexpr uintptr_t GetWorldAddr = 0x54D4D0;
	constexpr uintptr_t WorldPlayerAddr = 0x70E810;
	constexpr uintptr_t GetHumanAddr = 0x13905A0;
	constexpr uintptr_t SelectAddr = 0x16A1000;
	constexpr uintptr_t GetSelectedAddr = 0x16A11F0;
	constexpr uintptr_t FightTypeAddr = 0x18112D0;
	constexpr uintptr_t DrawAddr = 0x1D44570;
	constexpr uintptr_t SetupStoreAddr = 0x1858953;
	constexpr uintptr_t SetupStoreBack = 0x1858959;
	constexpr uintptr_t CapAddr = 0x14E4E90;
	constexpr uintptr_t SetCountAddr = 0x11A1ED0;
	constexpr uintptr_t ToolUseAddr = 0x13FAB80;
	constexpr uintptr_t InterfaceVtable = 0x26EB840;
	constexpr uintptr_t ConsumeSlot = InterfaceVtable + 0x20;
	constexpr uintptr_t ConsumeOriginal = 0x169F7E0;
	constexpr uintptr_t OwnerCellAddr = 0x12C20A0;
	constexpr uintptr_t OwnerEntityAddr = 0x12E7CE0;
	constexpr uintptr_t InventoryAddAddr = 0x17F11E0;
	constexpr uintptr_t InventoryRemoveAddr = 0x17F1440;
	constexpr uintptr_t ProgressionEntryAddr = 0x116CB60;
	constexpr uintptr_t FreeHandleAddr = 0xA094D0;
	constexpr uintptr_t HandleManager = 0x4DD5FA0;
	constexpr uintptr_t PpmGlobal = 0x4DEEDDC;
	constexpr uint32_t PpmVtable = 0x26AF650;
	constexpr uintptr_t EssGlobal = 0x4E3C820;
	constexpr uint32_t EssVtable = 0x2729190;
	constexpr uint32_t WeaponVtable = 0x27106A8;
	constexpr uint32_t RechargeableVtable = 0x269E140;
	constexpr uint64_t MacheteItem = 0x76816FFF9ull; // SW_Machete

	const char* const SelectionNames[] = { "Unarmed", "AssassinBlade", "Sword", "Heavy", "Dagger", "Long", "CrossBow", "Musket", "Blunt", "DualWield", "Machete", "SwivelGun" };

	// ------------------------------------------------------------------ settings

	struct
	{
		bool Enabled = true;
		int PumpMinMs = 33;

		bool StylesEnabled = true;
		int OneSwordFightType = 1;
		int MacheteFightType = 2;
		int RealMacheteFightType = 2;
		bool OneSwordAuto = false;

		bool InfiniteRopeDarts = true;
		bool InfiniteKnives = true;
		bool InfiniteBlowpipeDarts = false;
		bool InfiniteBullets = false;
		bool InfiniteSmokeBombs = false;
		bool TopUp = true;
		bool GrantIfNone = true;
		int GrantCount = 3;
		int SettleMs = 20000;
		int RechargeMin = 5;
		uint32_t KeepFullType = 0x20;
		uint64_t RopeDartItem = 0x329B20B6Aull; // ACGA_Rechargeable_Rope_Darts

		bool Items = true;
		bool RemoveMachete = false;
		uint64_t GiveMachete = 0;
		uint64_t OneSwordPrimary = 0x7815404F7ull;   // ACGA_MW_Officer_Smallswords_Primary
		uint64_t OneSwordSecondary = 0x781540F19ull; // ACGA_MW_Officer_Smallswords_Secondary
		uint64_t RopeDartWeapon = 0x10DA4FB8Eull;    // ACGA_WR_Player-RopeDart
		uint64_t RopeDartPouch = 0x9428E04C9ull;     // ACGA_Upgrade_RopeDart_Pouch_1
	} Settings;

	uint64_t GetU64(const char* section, const char* key, uint64_t defaultValue)
	{
		char text[32];
		sprintf_s(text, "0x%llX", static_cast<unsigned long long>(defaultValue));

		return _strtoui64(cp::Config::GetString(section, key, text).c_str(), nullptr, 0);
	}

	void LoadSettings()
	{
		auto& s = Settings;
		s.Enabled = cp::Config::GetBool("General", "Enabled", s.Enabled);
		s.PumpMinMs = cp::Config::GetInt("General", "PumpMinMs", s.PumpMinMs);

		s.StylesEnabled = cp::Config::GetBool("Style", "Enabled", s.StylesEnabled);
		s.OneSwordFightType = cp::Config::GetInt("Style", "OneSwordFightType", s.OneSwordFightType);
		s.MacheteFightType = cp::Config::GetInt("Style", "MacheteFightType", s.MacheteFightType);
		s.RealMacheteFightType = cp::Config::GetInt("Style", "RealMacheteFightType", s.RealMacheteFightType);
		s.OneSwordAuto = cp::Config::GetBool("Style", "OneSwordAuto", s.OneSwordAuto);

		s.InfiniteRopeDarts = cp::Config::GetBool("Tools", "InfiniteRopeDarts", s.InfiniteRopeDarts);
		s.InfiniteKnives = cp::Config::GetBool("Tools", "InfiniteKnives", s.InfiniteKnives);
		s.InfiniteBlowpipeDarts = cp::Config::GetBool("Tools", "InfiniteBlowpipeDarts", s.InfiniteBlowpipeDarts);
		s.InfiniteBullets = cp::Config::GetBool("Tools", "InfiniteBullets", s.InfiniteBullets);
		s.InfiniteSmokeBombs = cp::Config::GetBool("Tools", "InfiniteSmokeBombs", s.InfiniteSmokeBombs);
		s.TopUp = cp::Config::GetBool("Tools", "TopUp", s.TopUp);
		s.GrantIfNone = cp::Config::GetBool("Tools", "GrantIfNone", s.GrantIfNone);
		s.GrantCount = cp::Config::GetInt("Tools", "GrantCount", s.GrantCount);
		s.SettleMs = cp::Config::GetInt("Tools", "SettleMs", s.SettleMs);
		s.RechargeMin = cp::Config::GetInt("Tools", "RechargeMin", s.RechargeMin);
		s.KeepFullType = static_cast<uint32_t>(GetU64("Tools", "KeepFullType", s.KeepFullType));
		s.RopeDartItem = GetU64("Tools", "RopeDartItem", s.RopeDartItem);

		s.Items = cp::Config::GetBool("Items", "Enabled", s.Items);
		s.RemoveMachete = cp::Config::GetBool("Items", "RemoveMachete", s.RemoveMachete);
		s.GiveMachete = GetU64("Items", "Machete", s.GiveMachete);
		s.OneSwordPrimary = GetU64("Items", "OneSwordPrimary", s.OneSwordPrimary);
		s.OneSwordSecondary = GetU64("Items", "OneSwordSecondary", s.OneSwordSecondary);
		s.RopeDartWeapon = GetU64("Items", "RopeDartWeapon", s.RopeDartWeapon);
		s.RopeDartPouch = GetU64("Items", "RopeDartPouch", s.RopeDartPouch);
	}

	// ------------------------------------------------------------------ memory

	template <class T>
	bool Read(uintptr_t address, T& out)
	{
		if (address < 0x10000)
		{
			return false;
		}

		__try
		{
			out = *reinterpret_cast<const T*>(address);

			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	template <class T>
	T ReadOr(uintptr_t address, T defaultValue)
	{
		T value;

		return Read(address, value) ? value : defaultValue;
	}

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

	uint32_t HandleObject(uint32_t hc)
	{
		uint32_t object = 0;
		int32_t flags = 0;

		if (!hc || !Read(hc, object) || !Read(hc + 8, flags))
		{
			return 0;
		}

		return object & static_cast<uint32_t>(flags >> 31);
	}

	uint64_t HandleId(uint32_t hc)
	{
		return hc ? (static_cast<uint64_t>(ReadOr<uint32_t>(hc + 0x10, 0)) << 32) | ReadOr<uint32_t>(hc + 0xC, 0) : 0;
	}

	// ------------------------------------------------------------------ engine calls

	uint32_t Player()
	{
		__try
		{
			uint32_t world = reinterpret_cast<uint32_t(__cdecl*)()>(GetWorldAddr)();

			return world ? reinterpret_cast<uint32_t(__fastcall*)(uint32_t, void*)>(WorldPlayerAddr)(world, nullptr) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	uint32_t GetHuman(uint32_t entity)
	{
		__try
		{
			return entity ? reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(GetHumanAddr)(entity) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	int Selected(uint32_t human)
	{
		__try
		{
			return reinterpret_cast<int(__fastcall*)(uint32_t, void*)>(GetSelectedAddr)(human, nullptr);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return -1;
		}
	}

	const char* SelectionName(int selection)
	{
		return selection >= 0 && selection < 12 ? SelectionNames[selection] : "?";
	}

	// Goes through the Select hook, like the game's own calls
	bool SelectType(uint32_t human, int type)
	{
		__try
		{
			reinterpret_cast<int(__fastcall*)(uint32_t, void*, int, int)>(SelectAddr)(human, nullptr, type, 1);

			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	// The handle in a Human inventory slot or hand (hands are 1 and 2)
	uint32_t SlotObject(uint32_t human, int slot)
	{
		__try
		{
			uint32_t iface = human + 0x10C;
			uint32_t getter = *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint32_t*>(iface) + 0x170);
			uint32_t* hc = reinterpret_cast<uint32_t*(__fastcall*)(uint32_t, void*, int)>(getter)(iface, nullptr, slot);

			return hc ? HandleObject(*hc) : 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return 0;
		}
	}

	int InterfaceCount(uint32_t human, uint32_t vtableOffset, int id)
	{
		__try
		{
			uint32_t iface = human + 0x10C;
			uint32_t getter = *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint32_t*>(iface) + vtableOffset);

			return reinterpret_cast<int(__fastcall*)(uint32_t, void*, int)>(getter)(iface, nullptr, id);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return -1;
		}
	}

	int ToolCount(uint32_t human, int tool)
	{
		return InterfaceCount(human, 0x90, tool);
	}

	int AmmoCount(uint32_t human, int weaponType)
	{
		return InterfaceCount(human, 0x8C, weaponType);
	}

	uint32_t WeaponComponent(uint32_t entity)
	{
		uint32_t components = 0;
		uint16_t count = 0;

		if (!entity || !Read(entity + 0x60, components) || !components || !Read(entity + 0x66, count) || count > 96)
		{
			return 0;
		}

		for (uint16_t i = 0; i < count; ++i)
		{
			uint32_t component = ReadOr<uint32_t>(components + 4u * i, 0);

			if (component && ReadOr<uint32_t>(component, 0) == WeaponVtable)
			{
				return component;
			}
		}

		return 0;
	}

	int WeaponTypeOf(uint32_t entity)
	{
		uint32_t weapon = WeaponComponent(entity);

		return weapon ? static_cast<int>(ReadOr<uint32_t>(weapon + 0x30, 0xFFFFFFFF)) : -1;
	}

	// The slot index is not the WeaponType (slot 3 holds type 7, slot 6 type 8): find by type
	uint32_t EntityOfType(uint32_t human, int type)
	{
		for (int slot = 0; slot < 34; ++slot)
		{
			uint32_t entity = SlotObject(human, slot);

			if (entity && WeaponTypeOf(entity) == type)
			{
				return entity;
			}
		}

		return 0;
	}

	uint64_t EquippedItemOfType(uint32_t human, int type)
	{
		uint32_t weapon = WeaponComponent(EntityOfType(human, type));

		return weapon ? HandleId(ReadOr<uint32_t>(weapon + 0x38, 0)) : 0;
	}

	uint32_t Ess()
	{
		uint32_t ess = ReadOr<uint32_t>(EssGlobal, 0);

		return ess && ReadOr<uint32_t>(ess, 0) == EssVtable ? ess : 0;
	}

	// The item's Handle<InventoryItemSettings> slot in the EconomicSystemSettings item list
	uint32_t ItemSlot(uint64_t item)
	{
		uint32_t ess = Ess();

		if (!ess)
		{
			return 0;
		}

		uint32_t items = ReadOr<uint32_t>(ess + 0x40, 0);
		uint16_t count = ReadOr<uint16_t>(ess + 0x46, 0);

		for (uint16_t i = 0; items && i < count && i < 8000; ++i)
		{
			if (HandleId(ReadOr<uint32_t>(items + 4u * i, 0)) == item)
			{
				return items + 4u * i;
			}
		}

		return 0;
	}

	void ReleaseHandle(uint32_t hc)
	{
		if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(hc + 4))) == 0 && (ReadOr<uint32_t>(hc + 8, 1) & 0xFFFFFF) == 0)
		{
			__try
			{
				reinterpret_cast<void(__fastcall*)(uintptr_t, void*, uint32_t)>(FreeHandleAddr)(HandleManager, nullptr, hc);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}
	}

	// Adds or removes n of the item in `slot`, owner = the player's own owner cell. Refused when the cell is not the player.
	bool ChangeItem(bool add, uint32_t slot, int count, const char* why)
	{
		uint32_t ppm = ReadOr<uint32_t>(PpmGlobal, 0);
		uint32_t player = Player();

		if (!ppm || ReadOr<uint32_t>(ppm, 0) != PpmVtable || !player || !slot)
		{
			cp::LogWarning("%s: no player or item", why);

			return false;
		}

		uint32_t cell = 0;
		uint32_t owner = 0;
		bool ok = false;

		__try
		{
			reinterpret_cast<void*(__fastcall*)(uint32_t, void*, uint32_t*)>(OwnerCellAddr)(ppm, nullptr, &cell);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			cell = 0;
		}

		if (!cell)
		{
			cp::LogWarning("%s: no owner cell", why);

			return false;
		}

		__try
		{
			owner = reinterpret_cast<uint32_t(__fastcall*)(uint32_t, void*, uint32_t*)>(OwnerEntityAddr)(ppm, nullptr, &cell);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			owner = 0;
		}

		if (owner == player)
		{
			__try
			{
				if (add)
				{
					reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t*, int, int, int, int)>(InventoryAddAddr)(slot, &cell, count, 1, 0, 1);
				}
				else
				{
					reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t*, int, int, int)>(InventoryRemoveAddr)(slot, &cell, count, 1, 0);
				}

				ok = true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				ok = false;
			}
		}

		cp::Log("%s: %s %llX x%d %s", why, add ? "add" : "remove", static_cast<unsigned long long>(HandleId(ReadOr<uint32_t>(slot, 0))), count,
			owner != player ? "refused (the owner cell is not the player)" : ok ? "done" : "exception");
		ReleaseHandle(cell);

		return ok;
	}

	// The item's progression entry made Available, as the game's unlock action does
	void MakeAvailable(uint32_t slot, const char* name)
	{
		uint32_t ppm = ReadOr<uint32_t>(PpmGlobal, 0);
		uint32_t entry = 0;

		if (!ppm || !slot)
		{
			return;
		}

		__try
		{
			entry = reinterpret_cast<uint32_t(__fastcall*)(uint32_t, void*, uint32_t*)>(ProgressionEntryAddr)(ppm + 0x214, nullptr, reinterpret_cast<uint32_t*>(slot));

			if (entry)
			{
				if (!*reinterpret_cast<uint8_t*>(entry + 0x11))
				{
					*reinterpret_cast<uint8_t*>(entry + 0x10) = 1;
				}

				*reinterpret_cast<uint8_t*>(entry + 0x11) = 1;
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			entry = 0;
		}

		if (!entry)
		{
			cp::LogWarning("%s: no progression entry", name);
		}
	}

	// ------------------------------------------------------------------ fight style

	// 0 the game's dual swords, 1 one sword, 2 machete style (the left sword alone, or the real machete when Edward has it)
	volatile LONG Style = 0;
	int StyleType[3] = { 0, 1, 2 };
	bool AutoStyle = false;
	volatile uint32_t PlayerHuman = 0;

	int Remap(uint32_t human, int type, bool fightType)
	{
		if (!human || human != PlayerHuman)
		{
			return type;
		}

		if (fightType && type == 9 && Settings.RealMacheteFightType)
		{
			return Settings.RealMacheteFightType;
		}

		LONG style = Style;

		if (!style || (type != 7 && type != 8))
		{
			return type;
		}

		return StyleType[style];
	}

	int(__fastcall* SelectOriginal)(uint32_t, void*, int, int) = nullptr;
	int(__fastcall* FightTypeOriginal)(uint32_t, void*, int) = nullptr;
	void* DrawOriginal = nullptr;

	int __fastcall SelectHook(uint32_t human, void* edx, int type, int force)
	{
		return SelectOriginal(human, edx, Remap(human, type, false), force);
	}

	int __fastcall FightTypeHook(uint32_t fight, void* edx, int type)
	{
		return FightTypeOriginal(fight, edx, Remap(ReadOr<uint32_t>(fight, 0), type, true));
	}

}

// Inline assembly can only name globals
static void* WeaponsDrawOriginal = nullptr;
static uintptr_t WeaponsSetupStoreBack = SetupStoreBack;

static int __cdecl WeaponsDrawRemap(uint32_t x, int type)
{
	return Remap(ReadOr<uint32_t>(x, 0), type, false);
}

static int __cdecl WeaponsSetupRemap(uint32_t fight, int type)
{
	if (type == 9 && Settings.RealMacheteFightType && ReadOr<uint32_t>(fight, 0) == PlayerHuman)
	{
		return Settings.RealMacheteFightType;
	}

	return type;
}

// 0x1D44570 thiscall(X, type, hand) retn 8: keeps every register, rewrites only the stacked type
static __declspec(naked) void WeaponsDrawHook()
{
	__asm
	{
		push eax
		push ecx
		push edx
		mov eax, [esp + 16]
		push eax
		push ecx
		call WeaponsDrawRemap
		add esp, 8
		mov [esp + 16], eax
		pop edx
		pop ecx
		pop eax
		jmp dword ptr [WeaponsDrawOriginal]
	}
}

// Replaces `mov [esi+1D8h], edi` at 0x1858953, eax, ecx and edx are not read before being written after it
static __declspec(naked) void WeaponsSetupStoreHook()
{
	__asm
	{
		push edi
		push esi
		call WeaponsSetupRemap
		add esp, 8
		mov [esi + 0x1D8], eax
		jmp dword ptr [WeaponsSetupStoreBack]
	}
}

namespace
{
	// ------------------------------------------------------------------ infinite tools

	bool InfiniteAmmo[40] = {};
	bool InfiniteTool[24] = {};
	volatile LONG ConsumeSkipped = 0;
	volatile LONG ToolSkipped = 0;

	bool(__fastcall* ConsumeOriginalFn)(uint32_t, void*, int, int) = reinterpret_cast<bool(__fastcall*)(uint32_t, void*, int, int)>(ConsumeOriginal);
	int(__fastcall* ToolUseOriginal)(uint32_t, void*, int, int, int) = nullptr;
	int(__fastcall* CapOriginal)(uint32_t, void*) = nullptr;

	bool __fastcall ConsumeHook(uint32_t iface, void* edx, int inventory, int type)
	{
		if (iface - 0x10C == PlayerHuman && type >= 0 && type < 40 && InfiniteAmmo[type])
		{
			InterlockedIncrement(&ConsumeSkipped);

			return true;
		}

		return ConsumeOriginalFn(iface, edx, inventory, type);
	}

	int __fastcall ToolUseHook(uint32_t self, void* edx, int tool, int deselect, int count)
	{
		if (tool >= 0 && tool < 24 && InfiniteTool[tool])
		{
			InterlockedIncrement(&ToolSkipped);

			return 0;
		}

		return ToolUseOriginal(self, edx, tool, deselect, count);
	}

	// Rechargeable containers of the kept-full type (rope darts) seen through the capacity call
	volatile uint32_t KeepFull[8] = {};
	volatile LONG KeepFullCount = 0;

	void NoteKeepFull(uint32_t container)
	{
		for (LONG i = 0; i < KeepFullCount && i < 8; ++i)
		{
			if (KeepFull[i] == container)
			{
				return;
			}
		}

		LONG i = InterlockedIncrement(&KeepFullCount) - 1;

		if (i < 8)
		{
			KeepFull[i] = container;
		}
	}

	// A container whose max is 0 drops every add (the rope darts of a save without the pouch upgrade): RechargeMin instead
	int __fastcall CapHook(uint32_t container, void* edx)
	{
		int max = CapOriginal(container, edx);

		if (ReadOr<uint32_t>(container, 0) != RechargeableVtable)
		{
			return max;
		}

		if (Settings.KeepFullType && ReadOr<uint32_t>(container + 4, 0) == Settings.KeepFullType)
		{
			NoteKeepFull(container);
		}

		return max > 0 || Settings.RechargeMin <= 0 ? max : Settings.RechargeMin;
	}

	// Game thread, once a second
	void TickKeepFull()
	{
		static DWORD last = 0;
		DWORD now = GetTickCount();

		if (!Settings.KeepFullType || now - last < 1000)
		{
			return;
		}

		last = now;

		for (LONG i = 0; i < KeepFullCount && i < 8; ++i)
		{
			uint32_t container = KeepFull[i];

			if (!container || ReadOr<uint32_t>(container, 0) != RechargeableVtable || ReadOr<uint32_t>(container + 4, 0) != Settings.KeepFullType)
			{
				continue;
			}

			__try
			{
				uint32_t max = static_cast<uint32_t>(reinterpret_cast<int(__fastcall*)(uint32_t, void*)>(CapAddr)(container, nullptr));

				if (*reinterpret_cast<uint32_t*>(container + 0xC) < max)
				{
					reinterpret_cast<uint32_t(__fastcall*)(uint32_t, void*, uint32_t)>(SetCountAddr)(container, nullptr, max);
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}
	}

	// Fallback for a use that does not go through the hooks: the count is kept at the highest seen, and a player with none
	// gets GrantCount once
	struct TopUpEntry
	{
		int Tool;
		uint64_t Item;
		bool KnifeSlot;
		int High;
		DWORD Last;
		int Grants;
	};

	TopUpEntry TopUps[2];
	int TopUpCount = 0;

	void TickTools(uint32_t human, DWORD now)
	{
		static uint32_t lastHuman = 0;
		static DWORD since = 0;

		if (!Settings.TopUp && !Settings.GrantIfNone)
		{
			return;
		}

		// The player Human is replaced on a load (and one already exists at the title screen)
		if (human != lastHuman)
		{
			lastHuman = human;
			since = now;

			for (int i = 0; i < TopUpCount; ++i)
			{
				TopUps[i].High = -1;
			}
		}

		if (now - since < static_cast<DWORD>(Settings.SettleMs))
		{
			return;
		}

		for (int i = 0; i < TopUpCount; ++i)
		{
			TopUpEntry& entry = TopUps[i];

			if (now - entry.Last < 2000)
			{
				continue;
			}

			entry.Last = now;
			int count = ToolCount(human, entry.Tool);

			if (count < 0)
			{
				continue;
			}

			uint32_t slot = 0;

			if (entry.KnifeSlot)
			{
				uint32_t ess = Ess();
				slot = ess ? ess + 0x84 : 0;
			}
			else
			{
				slot = ItemSlot(entry.Item);
			}

			if (entry.High < 0)
			{
				if (count == 0 && Settings.GrantIfNone && slot && entry.Grants < 50)
				{
					ChangeItem(true, slot, Settings.GrantCount, entry.Tool == 4 ? "Rope darts" : "Throwing knives");
					entry.Grants += Settings.GrantCount;
				}

				entry.High = count;

				continue;
			}

			if (count > entry.High)
			{
				entry.High = count;
			}
			else if (Settings.TopUp && count < entry.High && slot && entry.Grants < 500)
			{
				ChangeItem(true, slot, entry.High - count, "Top up");
				entry.Grants += entry.High - count;
			}
		}
	}

	// ------------------------------------------------------------------ items and style on the game thread

	void SetStyle(int style, const char* why)
	{
		uint32_t human = PlayerHuman;

		// The real machete (SW_Machete) when Edward has it, his left sword otherwise
		StyleType[2] = human && EntityOfType(human, 9) ? 9 : Settings.MacheteFightType;
		StyleType[1] = Settings.OneSwordFightType;

		if (strcmp(why, "auto") != 0)
		{
			AutoStyle = false;
		}

		LONG old = InterlockedExchange(&Style, style);
		int before = human ? Selected(human) : -1;

		if (human)
		{
			SelectType(human, style ? StyleType[style] : 7);
		}

		cp::Log("Style %ld -> %d (%s), selected %s -> %s", old, style, why, SelectionName(before), human ? SelectionName(Selected(human)) : "-");
	}

	void GiveItems(uint32_t human)
	{
		static bool given = false;

		// Once per game session, the save keeps what was added
		if (!given)
		{
			given = true;

			const struct
			{
				uint64_t Id;
				const char* Name;
			} items[] =
			{
				{ Settings.GiveMachete, "Machete" },
				{ Settings.OneSwordPrimary, "One sword primary" },
				{ Settings.OneSwordSecondary, "One sword secondary" },
				{ Settings.RopeDartWeapon, "Rope dart" },
				{ Settings.RopeDartPouch, "Rope dart pouch" },
			};

			for (auto& item : items)
			{
				if (!item.Id)
				{
					continue;
				}

				uint32_t slot = ItemSlot(item.Id);

				if (!slot)
				{
					cp::LogWarning("%s %llX is not in the item list", item.Name, static_cast<unsigned long long>(item.Id));

					continue;
				}

				char key[32];
				sprintf_s(key, "%llX", static_cast<unsigned long long>(item.Id));

				if (!cp::Config::GetBool("Given", key, false) && ChangeItem(true, slot, 1, item.Name))
				{
					cp::Config::SetBool("Given", key, true);
				}

				MakeAvailable(slot, item.Name);
			}
		}

		if (Settings.RemoveMachete && !cp::Config::GetBool("Removed", "76816FFF9", false))
		{
			uint32_t slot = ItemSlot(MacheteItem);

			if (Selected(human) == 10)
			{
				SelectType(human, 9);
			}

			if (!slot || !EntityOfType(human, 9) || ChangeItem(false, slot, 1, "Machete"))
			{
				cp::Config::SetBool("Removed", "76816FFF9", true);
			}
		}
	}

	void TickItemsAndStyle(uint32_t human, DWORD now)
	{
		static DWORD last = 0;

		if (now - last < 200)
		{
			return;
		}

		last = now;

		if (Settings.Items)
		{
			static uint32_t lastHuman = 0;
			static DWORD since = 0;
			static bool done = false;

			if (human != lastHuman)
			{
				lastHuman = human;
				since = now;
				done = false;
			}

			if (!done && now - since >= static_cast<DWORD>(Settings.SettleMs))
			{
				done = true;
				GiveItems(human);
			}
		}

		// The one-sword pair equipped: one-sword style, another pair: back to dual swords if we set it
		if (Settings.StylesEnabled && Settings.OneSwordAuto && Settings.OneSwordPrimary)
		{
			static DWORD lastCheck = 0;

			if (now - lastCheck >= 1000)
			{
				lastCheck = now;
				uint64_t primary = EquippedItemOfType(human, 7);

				if (primary == Settings.OneSwordPrimary && Style == 0)
				{
					SetStyle(1, "auto");
					AutoStyle = true;
				}
				else if (primary && primary != Settings.OneSwordPrimary && AutoStyle && Style == 1)
				{
					SetStyle(0, "auto");
				}
			}
		}

		// Keep the style's selection: the game selects dual swords again after some tools. The left hand busy is a knife
		// throw in progress, left alone.
		if (Style && Selected(human) == 9 && !SlotObject(human, 2))
		{
			SelectType(human, StyleType[Style]);
		}

		TickKeepFull();
	}

	void LogStatus()
	{
		uint32_t human = PlayerHuman;

		if (!human)
		{
			cp::Log("Status: no player");

			return;
		}

		cp::Log("Status: selected %s, style %ld, swords %llX / %llX", SelectionName(Selected(human)), Style,
			static_cast<unsigned long long>(EquippedItemOfType(human, 7)), static_cast<unsigned long long>(EquippedItemOfType(human, 8)));
		cp::Log("Status: rope darts %d, throwing knives %d, smoke bombs %d, darts %d / %d / %d, bullets %d", ToolCount(human, 4), ToolCount(human, 7),
			ToolCount(human, 5), ToolCount(human, 16), ToolCount(human, 17), ToolCount(human, 18), AmmoCount(human, 14));
		cp::Log("Status: uses skipped, ammo %ld, tools %ld, kept-full containers %ld", ConsumeSkipped, ToolSkipped, KeepFullCount);
	}

	// ------------------------------------------------------------------ requests and pump

	enum class Request
	{
		Style,
		ToggleStyle,
		Status,
	};

	struct Pending
	{
		Request Kind;
		int Value;
	};

	std::mutex RequestMutex;
	Pending Requests[16];
	int RequestCount = 0;

	void Queue(Request kind, int value = 0)
	{
		std::lock_guard<std::mutex> lock(RequestMutex);

		if (RequestCount < 16)
		{
			Requests[RequestCount++] = { kind, value };
		}
	}

	void RunRequests()
	{
		Pending pending[16];
		int count = 0;

		{
			std::unique_lock<std::mutex> lock(RequestMutex, std::try_to_lock);

			if (!lock.owns_lock())
			{
				return;
			}

			count = RequestCount;
			memcpy(pending, Requests, sizeof(Pending) * count);
			RequestCount = 0;
		}

		for (int i = 0; i < count; ++i)
		{
			switch (pending[i].Kind)
			{
			case Request::Style:
				SetStyle(pending[i].Value, "key");
				break;
			case Request::ToggleStyle:
				SetStyle(Style == pending[i].Value ? 0 : pending[i].Value, "key");
				break;
			case Request::Status:
				LogStatus();
				break;
			}
		}
	}

	void DropRequests()
	{
		std::lock_guard<std::mutex> lock(RequestMutex);
		RequestCount = 0;
	}

	volatile LONG InTick = 0;
	volatile LONG InWorld = 0;
	DWORD LastResolve = 0;

	// The Human update runs on several worker threads at once, one Human each: the work runs only inside the player's own
	// update, one at a time, and at most once per PumpMinMs of real time so its timings do not depend on the frame rate
	void __cdecl Pump(uint32_t human)
	{
		if (!Settings.Enabled)
		{
			return;
		}

		DWORD now = GetTickCount();

		if (human != PlayerHuman)
		{
			if (now - LastResolve < 250)
			{
				return;
			}

			LastResolve = now;
			PlayerHuman = GetHuman(Player());

			if (human != PlayerHuman)
			{
				return;
			}
		}

		if (InterlockedCompareExchange(&InTick, 1, 0) != 0)
		{
			return;
		}

		// The game replaces the player's Human on loads and equipment changes
		if (now - LastResolve > 500)
		{
			LastResolve = now;
			PlayerHuman = GetHuman(Player());

			if (human != PlayerHuman)
			{
				InterlockedExchange(&InTick, 0);

				return;
			}
		}

		static LARGE_INTEGER frequency = {};
		static LARGE_INTEGER lastWork = {};
		LARGE_INTEGER counter;

		if (!frequency.QuadPart)
		{
			QueryPerformanceFrequency(&frequency);
		}

		QueryPerformanceCounter(&counter);

		if (lastWork.QuadPart && (counter.QuadPart - lastWork.QuadPart) * 1000 < static_cast<LONGLONG>(Settings.PumpMinMs) * frequency.QuadPart)
		{
			InterlockedExchange(&InTick, 0);

			return;
		}

		lastWork = counter;

		// A player Human already updates at the title screen: in the world = the same Human for 300 updates. Key presses
		// made before are dropped.
		static uint32_t seenHuman = 0;
		static int seenTicks = 0;

		if (!InWorld)
		{
			if (human != seenHuman)
			{
				seenHuman = human;
				seenTicks = 0;
			}

			if (++seenTicks < 300)
			{
				InterlockedExchange(&InTick, 0);

				return;
			}

			InWorld = 1;
			DropRequests();
		}

		__try
		{
			RunRequests();
			TickTools(human, now);
			TickItemsAndStyle(human, now);
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			cp::LogError("Exception %08X in the tick", GetExceptionCode());
		}

		InterlockedExchange(&InTick, 0);
	}

	// ------------------------------------------------------------------ hooks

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

	// ------------------------------------------------------------------ panel

	void Checkbox(const char* label, const char* section, const char* key, bool* value)
	{
		if (ImGui::Checkbox(label, value))
		{
			cp::Config::SetBool(section, key, *value);
		}
	}

	void __cdecl RenderPanel(void*)
	{
		auto& s = Settings;
		Checkbox("Enabled", "General", "Enabled", &s.Enabled);

		ImGui::SeparatorText("Fight style");

		if (!s.StylesEnabled)
		{
			ImGui::TextDisabled("Off in the ini ([Style] Enabled), needs a restart.");
		}
		else
		{
			int style = Style;

			if (ImGui::RadioButton("Dual swords", style == 0))
			{
				Queue(Request::Style, 0);
			}

			ImGui::SameLine();

			if (ImGui::RadioButton("One sword", style == 1))
			{
				Queue(Request::Style, 1);
			}

			ImGui::SameLine();

			if (ImGui::RadioButton("Machete", style == 2))
			{
				Queue(Request::Style, 2);
			}

			cp::Gui::HelpMarker("One sword: Edward fights with his right sword alone. Machete: his left sword alone with the light weapon moves, or the real machete when he has it. Also on the Weapons keybinds.");
			Checkbox("One sword when the officer smallswords are equipped", "Style", "OneSwordAuto", &s.OneSwordAuto);
		}

		ImGui::SeparatorText("Tools");
		ImGui::TextDisabled("Infinite tools are set in the ini ([Tools]), they apply after a restart.");
		ImGui::Text("Rope darts %s, throwing knives %s, blowpipe darts %s, bullets %s, smoke bombs %s", s.InfiniteRopeDarts ? "infinite" : "normal",
			s.InfiniteKnives ? "infinite" : "normal", s.InfiniteBlowpipeDarts ? "infinite" : "normal", s.InfiniteBullets ? "infinite" : "normal",
			s.InfiniteSmokeBombs ? "infinite" : "normal");

		ImGui::SeparatorText("Items");
		ImGui::TextDisabled("Given once per save ([Given] in the ini), with Items enabled.");

		if (ImGui::Button("Write status to the log"))
		{
			Queue(Request::Status);
		}
	}

	void __cdecl DualSwordsKey(void*)
	{
		Queue(Request::Style, 0);
	}

	void __cdecl OneSwordKey(void*)
	{
		Queue(Request::ToggleStyle, 1);
	}

	void __cdecl MacheteKey(void*)
	{
		Queue(Request::ToggleStyle, 2);
	}
}

bool ModuleLoad()
{
	LoadSettings();

	if (!Settings.Enabled)
	{
		cp::Log("Disabled in the ini");

		return false;
	}

	auto& s = Settings;
	InfiniteAmmo[25] = InfiniteTool[4] = s.InfiniteRopeDarts;
	InfiniteTool[7] = s.InfiniteKnives;
	InfiniteAmmo[19] = InfiniteAmmo[20] = InfiniteAmmo[21] = s.InfiniteBlowpipeDarts;
	InfiniteTool[16] = InfiniteTool[17] = InfiniteTool[18] = s.InfiniteBlowpipeDarts;
	InfiniteAmmo[5] = InfiniteAmmo[14] = InfiniteAmmo[26] = InfiniteAmmo[30] = InfiniteAmmo[31] = InfiniteAmmo[33] = s.InfiniteBullets;
	InfiniteTool[5] = s.InfiniteSmokeBombs;

	if (s.InfiniteRopeDarts)
	{
		TopUps[TopUpCount++] = { 4, s.RopeDartItem, false, -1, 0, 0 };
	}

	if (s.InfiniteKnives)
	{
		TopUps[TopUpCount++] = { 7, 0, true, -1, 0, 0 };
	}

	bool anyAmmo = false;
	bool anyTool = false;

	for (bool b : InfiniteAmmo)
	{
		anyAmmo |= b;
	}

	for (bool b : InfiniteTool)
	{
		anyTool |= b;
	}

	// Every engine function called or hooked (AC4BFSP.exe), checked before anything is patched
	static const struct
	{
		uintptr_t Address;
		uint8_t Bytes[8];
	} checks[] =
	{
		{ GetWorldAddr, { 0xA1, 0x30, 0x16, 0xAC, 0x02, 0x85, 0xC0, 0x74 } },
		{ WorldPlayerAddr, { 0x8B, 0x81, 0xF8, 0x07, 0x00, 0x00, 0x8B, 0x48 } },
		{ GetHumanAddr, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x50, 0xE8 } },
		{ GetSelectedAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x56, 0x8B } },
		{ OwnerCellAddr, { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x8B, 0x0D } },
		{ OwnerEntityAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x8B, 0x81 } },
		{ InventoryAddAddr, { 0x55, 0x8B, 0xEC, 0x57, 0x8B, 0x7D, 0x10, 0x85 } },
		{ InventoryRemoveAddr, { 0x55, 0x8B, 0xEC, 0x57, 0x8B, 0x7D, 0x10, 0x85 } },
		{ ProgressionEntryAddr, { 0x55, 0x8B, 0xEC, 0x0F, 0xB7, 0x51, 0x0A, 0x53 } },
		{ FreeHandleAddr, { 0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0xF9, 0x8D } },
		{ SetCountAddr, { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0xE8, 0xB5 } },
		{ SelectAddr, { 0x55, 0x8B, 0xEC, 0x8B, 0x81, 0x08, 0x01, 0x00 } },
		{ FightTypeAddr, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x56, 0x8B } },
		{ DrawAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B } },
		{ CapAddr, { 0x53, 0x8B, 0x1D, 0x20, 0xC8, 0xE3, 0x04, 0x56 } },
		{ ToolUseAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x56 } },
		{ SetupStoreAddr, { 0x89, 0xBE, 0xD8, 0x01, 0x00, 0x00, 0x80, 0xBE } },
	};

	for (auto& check : checks)
	{
		if (!BytesAre(check.Address, check.Bytes, sizeof(check.Bytes)))
		{
			cp::LogError("Game code at %08X differs, not installed", static_cast<unsigned>(check.Address));

			return false;
		}
	}

	if (ReadOr<uint32_t>(ConsumeSlot, 0) != ConsumeOriginal)
	{
		cp::LogError("Ammo use slot %08X differs, not installed", static_cast<unsigned>(ConsumeSlot));

		return false;
	}

	if (!cp::HumanUpdate::Add(Pump))
	{
		return false;
	}

	// From here on a refused patch turns its feature off, the module stays loaded (its code is in use)
	if (s.StylesEnabled)
	{
		SelectOriginal = reinterpret_cast<decltype(SelectOriginal)>(InlineHook(SelectAddr, { 0x55, 0x8B, 0xEC, 0x8B, 0x81, 0x08, 0x01, 0x00, 0x00 }, SelectHook));
		FightTypeOriginal = reinterpret_cast<decltype(FightTypeOriginal)>(InlineHook(FightTypeAddr, { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08 }, FightTypeHook));
		WeaponsDrawOriginal = InlineHook(DrawAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 }, WeaponsDrawHook);

		if (s.RealMacheteFightType)
		{
			cp::Patch::Jump(SetupStoreAddr, 6, WeaponsSetupStoreHook, { 0x89, 0xBE, 0xD8, 0x01, 0x00, 0x00 });
		}

		if (!SelectOriginal || !FightTypeOriginal || !WeaponsDrawOriginal)
		{
			cp::LogError("Fight style hooks refused, the styles do not apply");
		}

		cp::Gui::AddKeybind("DualSwords", 'L', DualSwordsKey);
		cp::Gui::AddKeybind("OneSword", 0, OneSwordKey);
		cp::Gui::AddKeybind("MacheteStyle", 0, MacheteKey);
	}

	if (anyAmmo)
	{
		uint32_t hook = reinterpret_cast<uint32_t>(&ConsumeHook);
		uint32_t original = static_cast<uint32_t>(ConsumeOriginal);
		cp::Patch::Bytes(ConsumeSlot, { static_cast<uint8_t>(original), static_cast<uint8_t>(original >> 8), static_cast<uint8_t>(original >> 16), static_cast<uint8_t>(original >> 24) },
			{ static_cast<uint8_t>(hook), static_cast<uint8_t>(hook >> 8), static_cast<uint8_t>(hook >> 16), static_cast<uint8_t>(hook >> 24) });
	}

	if (anyTool)
	{
		ToolUseOriginal = reinterpret_cast<decltype(ToolUseOriginal)>(InlineHook(ToolUseAddr, { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 }, ToolUseHook));
	}

	if (s.RechargeMin > 0 || s.KeepFullType)
	{
		CapOriginal = reinterpret_cast<decltype(CapOriginal)>(InlineHook(CapAddr, { 0x53, 0x8B, 0x1D, 0x20, 0xC8, 0xE3, 0x04 }, CapHook));
	}

	cp::Gui::AddPanel("Weapons", RenderPanel);
	cp::Log("Installed");

	return true;
}
