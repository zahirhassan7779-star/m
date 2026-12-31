#include "CarLock.h"
#include "Menu.h"
#include "submenu_enum.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Natives\natives2.h"
#include "..\Memory\GTAmemory.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <vector>

namespace CarLock
{
	static const char* UNLOCK_LABEL = "Unlock This Car (Enter Password)";

	static bool loaded = false;
	static std::map<std::string, unsigned> passwords; // car key -> password hash (saved)
	static std::set<std::string> opened;              // unlocked until "Lock Now" or game restart
	static std::set<int> shut;                        // vehicles we locked, so only these get reopened
	static std::map<int, std::string> handleKeys;     // to follow a number plate change
	static int newScope = 0;                          // what a new password covers
	static const std::vector<std::string> scopeNames{ "Model + Plate", "Model (Any Plate)", "Plate Only" };

	static std::string Folder() { return ExePathA(true) + "scripts\\CarGarage\\"; }

	static void Load()
	{
		if (loaded) return;
		loaded = true;
		std::ifstream f(Folder() + "carlocks.txt");
		std::string line;
		while (std::getline(f, line))
		{
			const size_t tab = line.rfind('\t');
			if (tab != std::string::npos)
				passwords[line.substr(0, tab)] = std::strtoul(line.c_str() + tab + 1, nullptr, 10);
		}
	}

	static void Save()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "carlocks.txt");
		for (const auto& p : passwords) f << p.first << "\t" << p.second << "\n";
	}

	// "model:plate" = that model with that plate, "M:model" = any plate, "P:plate" = any model
	static std::string KeyFor(int veh, int scope)
	{
		const std::string model = std::to_string(GET_ENTITY_MODEL(veh));
		const std::string plate = GET_VEHICLE_NUMBER_PLATE_TEXT(veh);
		if (scope == 1) return "M:" + model;
		if (scope == 2) return "P:" + plate;
		return model + ":" + plate;
	}

	// the saved password that covers this car, "" = none
	static std::string Find(int veh)
	{
		for (int scope : { 0, 2, 1 })
		{
			const std::string key = KeyFor(veh, scope);
			if (passwords.count(key)) return key;
		}
		return "";
	}

	static unsigned HashOf(const std::string& key, const std::string& password)
	{
		unsigned h = 2166136261u;
		for (unsigned char c : key + "#" + password) h = (h ^ c) * 16777619u;
		return h;
	}

	bool IsLockedCar(int veh)
	{
		Load();
		if (!veh || !DOES_ENTITY_EXIST(veh)) return false;
		const std::string key = Find(veh);
		return !key.empty() && !opened.count(key);
	}

	static void DrawLine(const std::string& text, float y, float scale)
	{
		SET_TEXT_FONT(0);
		SET_TEXT_SCALE(scale, scale);
		SET_TEXT_COLOUR(255, 255, 255, 255);
		SET_TEXT_WRAP(0.0f, 1.0f);
		SET_TEXT_CENTRE(TRUE);
		BEGIN_TEXT_COMMAND_DISPLAY_TEXT("STRING");
		ADD_TEXT_COMPONENT_SUBSTRING_PLAYER_NAME(text.c_str());
		END_TEXT_COMMAND_DISPLAY_TEXT(0.5f, y, 0);
	}

	static bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

	// own input box that shows only stars; "" = cancelled
	static std::string Ask(const std::string& title)
	{
		std::string typed;
		bool was[256];
		for (int vk = 0; vk < 256; vk++) was[vk] = Down(vk); // keys already held do not count

		int closing = 0; // 1 = Enter, 2 = Esc
		DWORD releasedAt = 0;
		for (;;)
		{
			DISABLE_ALL_CONTROL_ACTIONS(0);
			DRAW_RECT(0.5f, 0.43f, 0.34f, 0.15f, 0, 0, 0, 210, 0);
			DrawLine(title, 0.37f, 0.4f);
			DrawLine(std::string(typed.size(), '*') + "_", 0.42f, 0.5f);
			DrawLine("Enter = OK    Esc = Cancel", 0.47f, 0.3f);

			if (!closing)
			{
				const bool shift = Down(VK_SHIFT);
				for (int vk = 0; vk < 256; vk++)
				{
					const bool now = Down(vk);
					const bool pressed = now && !was[vk];
					was[vk] = now;
					if (!pressed) continue;
					if (vk == VK_RETURN) closing = 1;
					else if (vk == VK_ESCAPE) closing = 2;
					else if (vk == VK_BACK) { if (!typed.empty()) typed.pop_back(); }
					else if (typed.size() >= 20) continue;
					else if (vk >= 'A' && vk <= 'Z') typed += static_cast<char>(shift ? vk : vk - 'A' + 'a');
					else if (vk >= '0' && vk <= '9') typed += static_cast<char>(vk);
					else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) typed += static_cast<char>('0' + vk - VK_NUMPAD0);
				}
			}
			else
			{
				// stay a moment after the key is released so the menu and pause screen do not get it
				if (Down(VK_RETURN) || Down(VK_ESCAPE)) releasedAt = 0;
				else if (!releasedAt) releasedAt = GetTickCount();
				else if (GetTickCount() - releasedAt > 300) break;
			}
			WAIT(0);
		}
		return closing == 1 ? typed : "";
	}

	static bool Check(const std::string& key)
	{
		const std::string text = Ask("Enter car password:");
		if (text.empty()) return false;
		if (HashOf(key, text) == passwords[key]) return true;
		Game::Print::PrintBottomCentre("~r~Wrong password");
		return false;
	}

	// asks twice, then saves and locks
	static void NewPassword(int veh, const std::string& key)
	{
		const std::string first = Ask("New password for this car:");
		if (first.empty()) return;
		if (Ask("Enter the same password again:") != first)
		{
			Game::Print::PrintBottomCentre("~r~Passwords do not match");
			return;
		}
		passwords[key] = HashOf(key, first);
		opened.erase(key);
		handleKeys[veh] = key;
		Save();
		Game::Print::PrintBottomCentre("~g~Car locked with password");
	}

	static void Apply(int veh)
	{
		const auto old = handleKeys.find(veh);
		if (old != handleKeys.end() && passwords.count(old->second) && old->second.compare(0, 2, "M:") != 0)
		{
			const std::string saved = old->second;
			const std::string plate = saved.substr(saved.find(':') + 1);
			const bool sameModel = saved.compare(0, 2, "P:") == 0
				|| std::to_string(GET_ENTITY_MODEL(veh)) == saved.substr(0, saved.find(':'));
			if (sameModel && plate != GET_VEHICLE_NUMBER_PLATE_TEXT(veh))
			{
				// another mod changed the plate of a locked car: put the old plate back
				if (!opened.count(saved))
				{
					SET_VEHICLE_NUMBER_PLATE_TEXT(veh, plate.c_str());
					return;
				}
				// plate changed while unlocked: the password is tied to the old plate
				passwords.erase(saved);
				opened.erase(saved);
				handleKeys.erase(veh);
				Save();
				Game::Print::PrintBottomCentre("~y~Plate changed: set the car password again");
				return;
			}
		}

		const std::string key = Find(veh);
		if (key.empty())
		{
			if (shut.erase(veh))
			{
				SET_VEHICLE_DOORS_LOCKED(veh, 1);
				SET_VEHICLE_UNDRIVEABLE(veh, false);
			}
			return;
		}
		handleKeys[veh] = key;

		if (!opened.count(key))
		{
			SET_VEHICLE_DOORS_LOCKED(veh, 2);
			shut.insert(veh);
			// whatever unlocked the doors or warped the player in, he cannot stay without the password
			const Ped me = PLAYER_PED_ID();
			const bool inside = IS_PED_IN_VEHICLE(me, veh, false) != 0;
			if (inside || GET_VEHICLE_PED_IS_TRYING_TO_ENTER(me) == veh)
			{
				if (inside)
				{
					SET_VEHICLE_ENGINE_ON(veh, false, true, true);
					SET_VEHICLE_UNDRIVEABLE(veh, true);
				}
				CLEAR_PED_TASKS_IMMEDIATELY(me);
				Game::Print::PrintBottomCentre("~r~Car is locked: press F and enter the password");
			}
		}
		else if (shut.erase(veh))
		{
			SET_VEHICLE_DOORS_LOCKED(veh, 1);
			SET_VEHICLE_UNDRIVEABLE(veh, false);
		}
	}

	void Tick()
	{
		Load();
		if (passwords.empty() && shut.empty()) return;

		const Ped me = PLAYER_PED_ID();
		const Vector3 pos = GET_ENTITY_COORDS(me, 1);
		std::vector<Entity> cars;
		GTAmemory::GetVehicleHandles(cars, pos, 40.0f);

		int nearest = 0;
		float best = 6.0f * 6.0f;
		for (const auto car : cars)
		{
			if (!DOES_ENTITY_EXIST(car)) continue;
			Apply(car);
			const Vector3 c = GET_ENTITY_COORDS(car, 1);
			const float dx = c.x - pos.x, dy = c.y - pos.y, dz = c.z - pos.z;
			const float d = dx * dx + dy * dy + dz * dz;
			if (d < best) { best = d; nearest = car; }
		}

		// 23 = enter vehicle (F)
		if (!IS_PED_IN_ANY_VEHICLE(me, 0) && (IS_CONTROL_JUST_PRESSED(0, 23) || IS_DISABLED_CONTROL_JUST_PRESSED(0, 23))
			&& IsLockedCar(nearest) && Check(Find(nearest)))
		{
			opened.insert(Find(nearest));
			Apply(nearest);
			Game::Print::PrintBottomCentre("~g~Unlocked, press F again");
		}
	}

	bool Blocks(int sub, const std::string& label)
	{
		const bool carMenu = sub >= SUB::VEHICLEOPS && sub <= SUB::MSLIGHTS
			&& !(sub >= SUB::SPAWNVEHICLE && sub <= SUB::FUNNYVEHICLES);
		if (!carMenu || label == UNLOCK_LABEL || label == "Teleport Into Closest Vehicle") return false;
		const Ped me = PLAYER_PED_ID();
		return IsLockedCar(GET_VEHICLE_PED_IS_IN(me, !IS_PED_IN_ANY_VEHICLE(me, 0)));
	}

	void MenuOptions(int veh)
	{
		Load();
		if (!veh || !DOES_ENTITY_EXIST(veh)) return;
		const std::string key = Find(veh);
		bool set = false, unlock = false, lockNow = false, change = false, remove = false;
		bool scopePlus = false, scopeMinus = false;

		if (key.empty())
		{
			AddTexter("Password For", newScope, scopeNames, null, scopePlus, scopeMinus);
			AddOption("Lock This Car With Password", set);
		}
		else
		{
			const int scope = key.compare(0, 2, "M:") == 0 ? 1 : key.compare(0, 2, "P:") == 0 ? 2 : 0;
			if (!opened.count(key)) AddOption(UNLOCK_LABEL, unlock);
			else
			{
				AddOption("Lock Car Now [" + scopeNames[scope] + "]", lockNow);
				AddOption("Change Car Password", change);
				AddOption("Remove Car Password", remove);
			}
		}

		if (scopePlus) newScope = (newScope + 1) % 3;
		if (scopeMinus) newScope = (newScope + 2) % 3;
		if (set) NewPassword(veh, KeyFor(veh, newScope));
		if (change) NewPassword(veh, key);
		if (unlock && Check(key)) { opened.insert(key); Apply(veh); Game::Print::PrintBottomCentre("~g~Car unlocked"); }
		if (lockNow) { opened.erase(key); Apply(veh); Game::Print::PrintBottomCentre("~g~Car locked"); }
		if (remove)
		{
			passwords.erase(key);
			opened.erase(key);
			Save();
			Apply(veh);
			Game::Print::PrintBottomCentre("Password removed");
		}
	}
}
