#include "PriceSystem.h"
#include "Menu.h"
#include "AccountSystem.h"
#include "submenu_enum.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Util\keyboard.h"
#include "..\Natives\natives2.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace PriceSystem
{
	static bool loaded = false, enabled = true, stationOnly = false;
	static int scope = 0; // 0 all cars, 1 model, 2 model + plate, 3 plate
	static const char* scopeNames[] = { "All Cars", "This Model", "This Model + Plate", "This Plate" };
	static std::map<std::string, int> prices;            // scopeKey|sub|label -> price
	static std::vector<Vector3> stations;

	static std::string Folder() { return ExePathA(true) + "scripts\\CarGarage\\"; }

	// undo / redo of prices, stations and settings (kept until the game closes)
	struct State { bool enabled, stationOnly; int scope; std::map<std::string, int> prices; std::vector<Vector3> stations; };
	static State last;
	static std::vector<State> undoStack, redoStack;
	static State Current() { return { enabled, stationOnly, scope, prices, stations }; }

	static void Write()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "menyoo_prices.txt");
		f << "set\t" << enabled << "\t" << scope << "\n";
		for (const auto& p : prices) f << "price\t" << p.first << "\t" << p.second << "\n";
		// stations.txt is also read by CarGarage.cs
		std::ofstream s(Folder() + "stations.txt");
		s << "only " << (stationOnly ? 1 : 0) << "\n";
		for (const auto& v : stations) s << v.x << " " << v.y << " " << v.z << "\n";
	}

	static void Save()
	{
		undoStack.push_back(last);
		redoStack.clear();
		last = Current();
		Write();
	}

	static void Step(std::vector<State>& from, std::vector<State>& to)
	{
		if (from.empty()) { Game::Print::PrintBottomCentre("Nothing left"); return; }
		to.push_back(last);
		last = from.back();
		from.pop_back();
		enabled = last.enabled; stationOnly = last.stationOnly; scope = last.scope;
		prices = last.prices; stations = last.stations;
		Write();
	}

	static void Load()
	{
		if (loaded) return;
		loaded = true;
		std::ifstream f(Folder() + "menyoo_prices.txt");
		std::string line;
		while (std::getline(f, line))
		{
			std::vector<std::string> a;
			std::stringstream ss(line);
			std::string part;
			while (std::getline(ss, part, '\t')) a.push_back(part);
			if (a.size() != 3) continue;
			if (a[0] == "set") { enabled = a[1] == "1"; scope = std::atoi(a[2].c_str()) & 3; }
			else if (a[0] == "price") prices[a[1]] = std::atoi(a[2].c_str());
		}
		std::ifstream s(Folder() + "stations.txt");
		while (std::getline(s, line))
		{
			if (line.rfind("only ", 0) == 0) { stationOnly = line == "only 1"; continue; }
			std::stringstream ss(line);
			float x, y, z;
			if (ss >> x >> y >> z) stations.push_back(Vector3(x, y, z));
		}
		last = Current();
	}

	static std::string CarKey(int s)
	{
		if (s == 0) return "*";
		Ped ped = PLAYER_PED_ID();
		Vehicle veh = GET_VEHICLE_PED_IS_IN(ped, true);
		if (!DOES_ENTITY_EXIST(veh)) return "";
		std::string model = std::to_string(GET_ENTITY_MODEL(veh));
		std::string plate = GET_VEHICLE_NUMBER_PLATE_TEXT(veh);
		if (s == 1) return "M" + model;
		if (s == 2) return "MP" + model + ":" + plate;
		return "P" + plate;
	}

	static std::string Id(int sub, const std::string& label) { return std::to_string(sub) + "|" + label; }

	// account menus and ped menus never have a price (pet shop is separate)
	static bool IsPedMenu(int sub)
	{
		if (sub == SUB::MODELCHANGER_ANIMAL) return false; // animals (pets) can have a price
		return (sub >= SUB::ACCOUNTS && sub <= SUB::ACCOUNT_PICK)
			|| (sub >= SUB::ANIMATIONSUB && sub <= SUB::PEDDECALS_INZONE)
			|| (sub >= SUB::PEDDAMAGET_CATEGORYLIST && sub <= SUB::PED_HEADFEATURES_SKINTONE)
			|| (sub >= SUB::SPOONER_PEDOPS && sub <= SUB::SPOONER_PEDOPS_WEAPON_INCATEGORY)
			|| sub == SUB::SPOONER_SPAWN_PED || sub == SUB::PEDGUN || sub == SUB::PEDGUN_ALLPEDS
			|| sub == SUB::CLONECOMPANIONSUB || sub == SUB::PEDEXPLOSIONSUB || sub == SUB::ANIMALRIDING
			|| sub == SUB::PEDFLAGMANAGER_NAMEDLIST || sub == SUB::PEDFLAGMANAGER_CUSTOM;
	}

	// picking a car from the Delivery menu is not a spawner action
	static bool DeliveryPick() { return Menu::currentsub_ar[Menu::currentsub_ar_index] == SUB::DELIVERY_CARS; }

	// most specific saved price wins
	int PriceOf(int sub, const std::string& label)
	{
		if (IsPedMenu(sub) || DeliveryPick()) return 0;
		Load();
		for (int s : { 2, 3, 1, 0 })
		{
			if (s != 0 && sub == SUB::MODELCHANGER_ANIMAL) continue;
			const std::string car = CarKey(s);
			if (car.empty()) continue;
			auto it = prices.find(car + "|" + Id(sub, label));
			if (it != prices.end()) return it->second;
		}
		return 0;
	}

	bool AtStation()
	{
		Load();
		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
		for (const auto& v : stations)
		{
			const float dx = v.x - me.x, dy = v.y - me.y, dz = v.z - me.z;
			if (dx * dx + dy * dy + dz * dz < 15.0f * 15.0f) return true;
		}
		return false;
	}

	bool IsLocked(int sub)
	{
		Load();
		const bool vehicleMenu = (sub >= SUB::VEHICLEOPS && sub <= SUB::MSLIGHTS) || sub == SUB::VEHICLE_SAVER || sub == SUB::VEHICLE_SAVER_INITEM;
		return stationOnly && vehicleMenu && !DeliveryPick() && !AtStation();
	}

	// money of the three story characters
	bool Pay(int cost, int preferred, int* payer)
	{
		if (AccountSystem::Enabled())
		{
			const int id = AccountSystem::Pay(cost, preferred);
			if (payer) *payer = id;
			return id != 0;
		}
		const Hash model = GET_ENTITY_MODEL(PLAYER_PED_ID());
		const char* stat = nullptr;
		if (model == GET_HASH_KEY("player_zero")) stat = "SP0_TOTAL_CASH";
		else if (model == GET_HASH_KEY("player_one")) stat = "SP1_TOTAL_CASH";
		else if (model == GET_HASH_KEY("player_two")) stat = "SP2_TOTAL_CASH";
		if (!stat)
		{
			Game::Print::PrintBottomCentre("~r~Prices need Michael, Franklin or Trevor");
			return false;
		}
		int cash = 0;
		STAT_GET_INT(GET_HASH_KEY(stat), &cash, -1);
		if (cash < cost)
		{
			Game::Print::PrintBottomCentre("~r~Not enough money: $" + std::to_string(cost));
			return false;
		}
		STAT_SET_INT(GET_HASH_KEY(stat), cash - cost, 1);
		Game::Print::PrintBottomCentre("-$" + std::to_string(cost));
		return true;
	}

	bool Allow(int sub, const std::string& label)
	{
		Load();
		if (sub == SUB::PRICESYSTEM || DeliveryPick()) return true;
		if (AccountSystem::PickingPed() && (IsPedMenu(sub) || sub == SUB::MODELCHANGER_ANIMAL || sub == SUB::SPOONER_SPAWN_PED)) return true;
		if (IsLocked(sub))
		{
			Game::Print::PrintBottomCentre("~r~Go to a marked service station");
			return false;
		}
		if (!enabled) return true;
		const int cost = PriceOf(sub, label);
		if (cost <= 0) return true;
		// work on a car is paid by the person it is registered to
		int owner = 0;
		const bool carMenu = (sub >= SUB::VEHICLEOPS && sub <= SUB::MSLIGHTS && !(sub >= SUB::SPAWNVEHICLE && sub <= SUB::FUNNYVEHICLES))
			|| (sub == SUB::DELIVERY && (label.rfind("Repair Car", 0) == 0 || label.rfind("Wash Car", 0) == 0));
		if (carMenu) owner = AccountSystem::OwnerOfVehicle(GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), true));
		return Pay(cost, owner);
	}

	// returns false if the keyboard was cancelled or the text is not a number
	static bool AskPrice(int current, int& out)
	{
		const std::string text = Game::InputBox("", 9U, "Enter price:", std::to_string(current));
		if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) return false;
		out = std::atoi(text.c_str());
		return true;
	}

	static void SetPrice(const std::string& key, int current)
	{
		int value = 0;
		if (!AskPrice(current, value)) return;
		if (value > 0) prices[key] = value;
		else prices.erase(key);
		Save();
	}

	void Highlighted(int sub, const std::string& label)
	{
		if (sub == SUB::PRICESYSTEM) return;
		if (!(GetAsyncKeyState(VK_SHIFT) & 0x8000) || !IsKeyJustUp(VirtualKey::P)) return;
		if (IsPedMenu(sub)) { Game::Print::PrintBottomCentre("No price in this menu"); return; }
		Load();
		const std::string car = CarKey(sub == SUB::MODELCHANGER_ANIMAL ? 0 : scope); // pet prices do not depend on a car
		if (car.empty()) { Game::Print::PrintBottomCentre("~r~Sit in a car first"); return; }
		SetPrice(car + "|" + Id(sub, label), PriceOf(sub, label));
	}

	void Sub_Menu()
	{
		Load();
		bool onOff = false, lockToggle = false, nextScope = false, mark = false, unmark = false, undo = false, redo = false;

		AddTitle("Price System");
		AddTickol("Price System", enabled, onOff, onOff, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddTickol("Lock Every Car Option To Service Station", stationOnly, lockToggle, lockToggle, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddOption(std::string("Shift+P Sets Price For: ") + scopeNames[scope], nextScope);
		AddOption("Mark Service Station Here", mark);
		AddOption("Remove Nearest Station (" + std::to_string(stations.size()) + " saved)", unmark);

		AddOption("Undo (" + std::to_string(undoStack.size()) + ")", undo);
		AddOption("Redo (" + std::to_string(redoStack.size()) + ")", redo);
		AddBreak("Saved Prices (Accept: change, 0: delete)");
		std::string edit;
		for (const auto& p : prices)
		{
			const size_t a = p.first.find('|'), b = p.first.find('|', a + 1);
			const std::string car = p.first.substr(0, a);
			bool pressed = false;
			AddOption(p.first.substr(b + 1) + (car == "*" ? "" : " [" + car + "]") + "  $" + std::to_string(p.second), pressed);
			if (pressed) edit = p.first;
		}

		if (undo || redo)
		{
			// the station lock must not be escaped with undo
			if (stationOnly && !AtStation()) Game::Print::PrintBottomCentre("~r~Go to a service station first");
			else Step(undo ? undoStack : redoStack, undo ? redoStack : undoStack);
			return;
		}
		if (onOff) { enabled = !enabled; Save(); }
		if (lockToggle)
		{
			if (!stationOnly && stations.empty()) Game::Print::PrintBottomCentre("~r~Mark a station first");
			else { stationOnly = !stationOnly; Save(); }
		}
		if (nextScope) { scope = (scope + 1) % 4; Save(); }
		// while locked, stations can only be changed with the lock switched off
		if ((mark || unmark) && stationOnly) { Game::Print::PrintBottomCentre("~r~Switch the station lock off first"); return; }
		if (mark)
		{
			stations.push_back(GET_ENTITY_COORDS(PLAYER_PED_ID(), 1));
			Save();
			Game::Print::PrintBottomCentre("Service station marked");
		}
		if (unmark && !stations.empty())
		{
			const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
			auto dist = [&me](const Vector3& v) { return (v.x - me.x) * (v.x - me.x) + (v.y - me.y) * (v.y - me.y); };
			stations.erase(std::min_element(stations.begin(), stations.end(), [&dist](const Vector3& l, const Vector3& r) { return dist(l) < dist(r); }));
			Save();
		}
		if (!edit.empty()) SetPrice(edit, prices[edit]);
	}
}
