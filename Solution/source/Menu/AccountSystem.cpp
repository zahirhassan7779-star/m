#include "AccountSystem.h"
#include "Menu.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Natives\natives2.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
#include <algorithm>
#include <iterator>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace AccountSystem
{
	struct Account { int id = 0; std::string name; long long balance = 0; unsigned model = 0; };
	struct Car { int owner = 0; std::string plate; unsigned model = 0; long long price = 0; };
	struct Land { int owner = 0; int shape = 0; float x = 0, y = 0, z = 0, heading = 0, a = 10, b = 10; long long price = 0; std::string name; };

	static std::vector<Account> accounts;
	static std::vector<Car> cars;
	static std::vector<Land> lands;
	static Land draft; // land being added
	static bool loaded = false, enabled = true, askWho = false;
	static int nextId = 1, activeId = 0;
	static int viewId = 0, carIndex = -1, landIndex = -1, pedFor = 0;
	enum Pick { TRANSFER, SELL_CAR, SELL_LAND, DELETE_ACCOUNT, TRANSFER_FROM };
	static Pick pick = TRANSFER;

	static std::string Folder() { return ExePathA(true) + "scripts\\CarGarage\\"; }
	static void Msg(const std::string& s) { Game::Print::PrintBottomCentre(s); }

	static void Save()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "accounts.txt");
		f << "set\t" << enabled << "\t" << askWho << "\t" << nextId << "\t" << activeId << "\n";
		for (const auto& a : accounts) f << "acc\t" << a.id << "\t" << a.name << "\t" << a.balance << "\t" << a.model << "\n";
		for (const auto& c : cars) f << "car\t" << c.owner << "\t" << c.plate << "\t" << c.model << "\t" << c.price << "\n";
		for (const auto& l : lands)
			f << "land\t" << l.owner << "\t" << l.shape << "\t" << l.x << "\t" << l.y << "\t" << l.z << "\t" << l.heading << "\t"
			  << l.a << "\t" << l.b << "\t" << l.price << "\t" << l.name << "\n";
	}

	static float F(const std::string& s) { return static_cast<float>(std::atof(s.c_str())); }
	static unsigned U(const std::string& s) { return static_cast<unsigned>(std::strtoul(s.c_str(), nullptr, 10)); }

	static void Load()
	{
		if (loaded) return;
		loaded = true;
		std::ifstream f(Folder() + "accounts.txt");
		std::string line, part;
		while (std::getline(f, line))
		{
			std::vector<std::string> v;
			std::stringstream ss(line);
			while (std::getline(ss, part, '\t')) v.push_back(part);
			if (v.size() == 5 && v[0] == "set") { enabled = v[1] == "1"; askWho = v[2] == "1"; nextId = std::atoi(v[3].c_str()); activeId = std::atoi(v[4].c_str()); }
			else if (v.size() == 5 && v[0] == "acc") accounts.push_back({ std::atoi(v[1].c_str()), v[2], std::atoll(v[3].c_str()), U(v[4]) });
			else if (v.size() == 5 && v[0] == "car") cars.push_back({ std::atoi(v[1].c_str()), v[2], U(v[3]), std::atoll(v[4].c_str()) });
			else if (v.size() == 11 && v[0] == "land")
				lands.push_back({ std::atoi(v[1].c_str()), std::atoi(v[2].c_str()), F(v[3]), F(v[4]), F(v[5]), F(v[6]), F(v[7]), F(v[8]), std::atoll(v[9].c_str()), v[10] });
		}
		if (accounts.empty()) // first run: your own account
		{
			accounts.push_back({ nextId++, "Franklin", 0, GET_HASH_KEY("player_one") });
			activeId = accounts.back().id;
			Save();
		}
		// the three story characters always have an account
		const char* story[3][2] = { { "Michael", "player_zero" }, { "Franklin", "player_one" }, { "Trevor", "player_two" } };
		for (const auto& s : story)
		{
			const unsigned model = GET_HASH_KEY(s[1]);
			bool found = false;
			for (const auto& a : accounts) if (a.model == model || a.name == s[0]) found = true;
			if (!found) { accounts.push_back({ nextId++, s[0], 0, model }); Save(); }
		}
	}

	static Account* Find(int id)
	{
		for (auto& a : accounts) if (a.id == id) return &a;
		return nullptr;
	}

	// names and plates compare without capitals or outer spaces
	static std::string Key(const std::string& s)
	{
		const size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
		if (a == std::string::npos) return "";
		std::string out = s.substr(a, b - a + 1);
		for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
		return out;
	}

	static std::string Ask(const std::string& title, int maxChars, const std::string& pre = "")
	{
		std::string s = Game::InputBox("", maxChars, title, pre);
		for (char& ch : s) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
		return s;
	}

	static bool AskMoney(const std::string& title, long long& out, long long pre = 0)
	{
		const std::string s = Ask(title, 12, std::to_string(pre));
		if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return false;
		out = std::atoll(s.c_str());
		return true;
	}

	bool Enabled() { Load(); return enabled; }

	int FindByName(const std::string& name)
	{
		Load();
		for (const auto& a : accounts) if (Key(a.name) == Key(name)) return a.id;
		return 0;
	}

	int CurrentId()
	{
		Load();
		const unsigned model = GET_ENTITY_MODEL(PLAYER_PED_ID());
		for (const auto& a : accounts) if (a.model == model) return a.id;
		return Find(activeId) ? activeId : accounts.front().id;
	}

	int Pay(long long cost, int preferred)
	{
		Load();
		Account* a = Find(preferred);
		if (!a) a = Find(CurrentId());
		if (askWho)
		{
			const std::string name = Ask("Pay from which account?", 20, a->name);
			if (name.empty()) return 0;
			a = Find(FindByName(name));
			if (!a) { Msg("~r~No account with this name"); return 0; }
		}
		if (a->balance < cost) { Msg("~r~" + a->name + ": not enough balance ($" + std::to_string(cost) + " needed)"); return 0; }
		a->balance -= cost;
		Save();
		Msg("-$" + std::to_string(cost) + " from " + a->name);
		return a->id;
	}

	static int CarAt(const std::string& plate, unsigned model)
	{
		for (size_t i = 0; i < cars.size(); i++)
			if (cars[i].model == model && Key(cars[i].plate) == Key(plate)) return static_cast<int>(i);
		return -1;
	}

	int OwnerOf(const std::string& plate, unsigned model)
	{
		Load();
		const int i = CarAt(plate, model);
		return i < 0 ? 0 : cars[i].owner;
	}

	int OwnerOfVehicle(int veh)
	{
		if (!DOES_ENTITY_EXIST(veh)) return 0;
		return OwnerOf(GET_VEHICLE_NUMBER_PLATE_TEXT(veh), GET_ENTITY_MODEL(veh));
	}

	void Register(int owner, const std::string& plate, unsigned model, long long price)
	{
		Load();
		if (!Find(owner)) return;
		const int i = CarAt(plate, model);
		if (i < 0) cars.push_back({ owner, plate, model, price });
		else { cars[i].owner = owner; if (price > 0) cars[i].price = price; }
		Save();
	}

	std::string SellToNpc(const std::string& plate, unsigned model, long long amount)
	{
		Load();
		const int i = CarAt(plate, model);
		Account* a = Find(i < 0 ? CurrentId() : cars[i].owner);
		if (!a) a = Find(CurrentId());
		a->balance += amount;
		if (i >= 0) { cars.erase(cars.begin() + i); carIndex = -1; }
		Save();
		return a->name;
	}

	void Replate(const std::string& oldPlate, unsigned model, const std::string& newPlate)
	{
		Load();
		const int i = CarAt(oldPlate, model);
		if (i < 0) return;
		cars[i].plate = newPlate;
		Save();
	}

	void RegistrationOption(int veh)
	{
		Load();
		if (!DOES_ENTITY_EXIST(veh)) return;
		const Account* owner = Find(OwnerOfVehicle(veh));
		bool pressed = false;
		AddOption("Car Registration Name: " + (owner ? owner->name : std::string("-")), pressed);
		if (!pressed) return;
		const std::string name = Ask("Car registration name:", 20, owner ? owner->name : "");
		if (name.empty()) return;
		const int id = FindByName(name);
		if (!id) { Msg("~r~No account with this name. Add it in Accounts."); return; }
		Register(id, GET_VEHICLE_NUMBER_PLATE_TEXT(veh), GET_ENTITY_MODEL(veh), 0);
		Msg("~g~Car registered to " + Find(id)->name);
	}

	static std::string CarName(const Car& c)
	{
		return std::string(GET_DISPLAY_NAME_FROM_VEHICLE_MODEL(c.model)) + " [" + c.plate + "]";
	}

	void OpenTransfer()
	{
		Load();
		pick = TRANSFER_FROM;
		Menu::SetSub_delayed = SUB::ACCOUNT_PICK;
	}

	bool PickingPed() { return pedFor != 0; }

	bool TakePed(unsigned model)
	{
		Account* a = Find(pedFor);
		if (!a) return false;
		for (auto& other : accounts) if (other.model == model) other.model = 0;
		a->model = model;
		pedFor = 0;
		Save();
		Msg("~g~This ped now holds the account of " + a->name);
		return true;
	}

	void Sub_List()
	{
		Load();
		bool onOff = false, ask = false, add = false, send = false;
		AddTitle("Accounts");
		AddTickol("Accounts System", enabled, onOff, onOff, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddTickol("Ask Who Pays Before Payment", askWho, ask, ask, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddOption("Add Account", add);
		AddOption("Transfer Money", send);
		AddBreak("Accounts");
		for (const auto& a : accounts)
		{
			bool pressed = false;
			AddOption(a.name + "  $" + std::to_string(a.balance), pressed);
			if (pressed) { viewId = a.id; Menu::SetSub_delayed = SUB::ACCOUNT_VIEW; }
		}
		if (send) OpenTransfer();
		if (onOff) { enabled = !enabled; Save(); }
		if (ask) { askWho = !askWho; Save(); }
		if (add)
		{
			const std::string name = Ask("Account name:", 20);
			if (Key(name).empty()) return;
			if (FindByName(name)) { Msg("~r~This name already exists"); return; }
			accounts.push_back({ nextId++, name, 0, 0 });
			Save();
		}
	}

	void Sub_View()
	{
		Load();
		Account* a = Find(viewId);
		if (!a) { AddTitle("Account"); return; }
		bool rename = false, balance = false, transfer = false, use = false, addLand = false, remove = false, ped = false;
		AddTitle(a->name);
		AddOption("Name: " + a->name, rename);
		AddOption("Your Balance: $" + std::to_string(a->balance), balance);
		AddOption("Transfer Money", transfer);
		AddOption("Play This Character As " + a->name, use);
		AddOption(std::string("Select Ped For This Account") + (a->model ? " (set)" : ""), ped);
		AddBreak("Vehicles");
		for (size_t i = 0; i < cars.size(); i++)
		{
			if (cars[i].owner != a->id) continue;
			bool pressed = false;
			AddOption(CarName(cars[i]), pressed);
			if (pressed) { carIndex = static_cast<int>(i); Menu::SetSub_delayed = SUB::ACCOUNT_VEHICLE; }
		}
		AddBreak("Property");
		for (size_t i = 0; i < lands.size(); i++)
		{
			if (lands[i].owner != a->id) continue;
			bool pressed = false;
			AddOption(lands[i].name, pressed);
			if (pressed) { landIndex = static_cast<int>(i); Menu::SetSub_delayed = SUB::ACCOUNT_LAND; }
		}
		AddOption("Add Land / House Here", addLand);
		AddBreak("Danger");
		AddOption("Delete This Account", remove);

		if (rename)
		{
			const std::string name = Ask("New name:", 20, a->name);
			if (Key(name).empty()) return;
			const int other = FindByName(name);
			if (other && other != a->id) { Msg("~r~This name already exists"); return; }
			a->name = name;
			Save();
		}
		if (balance) { long long v; if (AskMoney("Your balance:", v, a->balance)) { a->balance = v; Save(); } }
		if (ped) { pedFor = a->id; Menu::SetSub_delayed = SUB::SPOONER_SPAWN_PED; }
		if (transfer) { pick = TRANSFER; Menu::SetSub_delayed = SUB::ACCOUNT_PICK; }
		if (use)
		{
			const unsigned model = GET_ENTITY_MODEL(PLAYER_PED_ID());
			for (auto& other : accounts) if (other.model == model) other.model = 0;
			a->model = model;
			activeId = a->id;
			Save();
			Msg("~g~This character is now " + a->name);
		}
		if (remove)
		{
			if (accounts.size() < 2) Msg("~r~You need at least one account");
			else { pick = DELETE_ACCOUNT; Menu::SetSub_delayed = SUB::ACCOUNT_PICK; }
		}
		if (addLand) { draft = Land(); draft.owner = a->id; Menu::SetSub_delayed = SUB::ACCOUNT_LAND_NEW; }
	}

	void Sub_Vehicle()
	{
		AddTitle("Vehicle");
		if (carIndex < 0 || carIndex >= static_cast<int>(cars.size())) return;
		bool sell = false;
		AddBreak(CarName(cars[carIndex]));
		AddOption("Sell This Vehicle To", sell);
		if (sell) { pick = SELL_CAR; Menu::SetSub_delayed = SUB::ACCOUNT_PICK; }
	}

	void Sub_Land()
	{
		AddTitle("Property");
		if (landIndex < 0 || landIndex >= static_cast<int>(lands.size())) return;
		Land& l = lands[landIndex];
		bool rename = false, sell = false, mark = false;
		AddBreak(l.shape == 0 ? "Circle, radius " + std::to_string(static_cast<int>(l.a)) + " m"
			: "Rectangle " + std::to_string(static_cast<int>(l.a)) + " x " + std::to_string(static_cast<int>(l.b)) + " m");
		AddOption("Name: " + l.name, rename);
		AddOption("Sell This Land To", sell);
		AddOption("Set Waypoint", mark);
		if (rename) { const std::string name = Ask("Property name:", 30, l.name); if (!Key(name).empty()) { l.name = name; Save(); } }
		if (sell) { pick = SELL_LAND; Menu::SetSub_delayed = SUB::ACCOUNT_PICK; }
		if (mark) SET_NEW_WAYPOINT(l.x, l.y);
	}

	// Left / Right changes by 1 m, Accept types the number
	static void SizeRow(const std::string& title, float& value)
	{
		bool type = false, plus = false, minus = false;
		AddTexter(title, 0, std::vector<std::string>{ std::to_string(static_cast<int>(value)) + " m" }, type, plus, minus);
		if (plus) value += 1.0f;
		if (minus) value -= 1.0f;
		if (type) { long long v; if (AskMoney(title + " in metres:", v, static_cast<long long>(value))) value = static_cast<float>(v > 500 ? 500 : v); }
		if (value < 1.0f) value = 1.0f;
		if (value > 500.0f) value = 500.0f;
	}

	void Sub_NewLand()
	{
		Load();
		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
		draft.x = me.x; draft.y = me.y; draft.z = me.z - 1.0f;
		draft.heading = GET_ENTITY_HEADING(PLAYER_PED_ID());

		bool shape = false, save = false;
		AddTitle("Add Land / House");
		AddOption(std::string("Shape: ") + (draft.shape == 0 ? "Circle" : "Rectangle"), shape);
		if (draft.shape == 0) SizeRow("Radius", draft.a);
		else { SizeRow("Width", draft.a); SizeRow("Length", draft.b); }
		AddOption("Save", save);

		if (shape) draft.shape = 1 - draft.shape;
		if (save)
		{
			Land l = draft;
			l.name = Ask("Property name:", 30);
			if (Key(l.name).empty()) return;
			if (!AskMoney("Price:", l.price)) return;
			if (l.price > 0 && !Pay(l.price, l.owner)) return;
			lands.push_back(l);
			Save();
			Msg("~g~Saved: " + l.name);
			Menu::SetSub_previous();
		}
	}

	// list of accounts for transfer and selling
	void Sub_Pick()
	{
		Load();
		AddTitle(pick == TRANSFER_FROM ? "Send From" : pick == TRANSFER ? "Transfer To" : pick == DELETE_ACCOUNT ? "Move Everything To" : "Sell To");
		int target = 0;
		for (const auto& a : accounts)
		{
			if (pick != TRANSFER_FROM && a.id == viewId) continue;
			bool pressed = false;
			AddOption(a.name, pressed);
			if (pressed) target = a.id;
		}
		if (!target) return;
		if (pick == TRANSFER_FROM) { viewId = target; pick = TRANSFER; return; }
		Account* from = Find(viewId);
		Account* to = Find(target);
		if (!from || !to) return;

		long long amount = 0;
		if (pick == DELETE_ACCOUNT)
		{
			// balance, vehicles and property move to the chosen account
			if (Key(Ask("Type YES to delete " + from->name, 3)) != "YES") return;
			to->balance += from->balance;
			if (!to->model) to->model = from->model;
			for (auto& c : cars) if (c.owner == viewId) c.owner = target;
			for (auto& l : lands) if (l.owner == viewId) l.owner = target;
			if (activeId == viewId) activeId = target;
			const std::string gone = from->name;
			for (size_t i = 0; i < accounts.size(); i++)
				if (accounts[i].id == viewId) { accounts.erase(accounts.begin() + i); break; }
			viewId = target; // the page behind now shows the receiving account
			Msg("~g~Deleted: " + gone);
		}
		else if (pick == TRANSFER)
		{
			if (!AskMoney("Amount to transfer:", amount) || amount <= 0) return;
			if (from->balance < amount) { Msg("~r~Not enough balance"); return; }
			from->balance -= amount;
			to->balance += amount;
			Msg("~g~$" + std::to_string(amount) + " sent to " + to->name);
		}
		else
		{
			const bool car = pick == SELL_CAR;
			const int i = car ? carIndex : landIndex;
			if (i < 0 || i >= static_cast<int>(car ? cars.size() : lands.size())) return;
			if (!AskMoney("Sale price:", amount, car ? cars[i].price : lands[i].price)) return;
			if (to->balance < amount) { Msg("~r~" + to->name + " has not enough balance"); return; }
			to->balance -= amount;
			from->balance += amount;
			if (car) { cars[i].owner = target; cars[i].price = amount; carIndex = -1; }
			else { lands[i].owner = target; lands[i].price = amount; landIndex = -1; }
			Msg("~g~Sold to " + to->name);
		}
		Save();
		Menu::SetSub_previous();
	}

	static void Line(float x1, float y1, float x2, float y2, float z)
	{
		for (float h = 0.1f; h <= 1.1f; h += 0.5f)
			DRAW_LINE(x1, y1, z + h, x2, y2, z + h, 80, 220, 120, 255);
		DRAW_LINE(x1, y1, z, x1, y1, z + 2.0f, 80, 220, 120, 255);
	}

	static void Draw(const Land& l)
	{
		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
		if (std::fabs(me.x - l.x) > 800.0f || std::fabs(me.y - l.y) > 800.0f) return;
		if (l.shape == 0)
		{
			DRAW_MARKER(1, l.x, l.y, l.z, 0, 0, 0, 0, 0, 0, l.a * 2, l.a * 2, 1.0f, 80, 220, 120, 100, false, false, 2, false, 0, 0, false);
			return;
		}
		const float r = l.heading * 0.0174532925f, c = std::cos(r), s = std::sin(r);
		float x[4], y[4];
		const float dx[4] = { -1, 1, 1, -1 }, dy[4] = { -1, -1, 1, 1 };
		for (int i = 0; i < 4; i++)
		{
			const float px = dx[i] * l.a / 2, py = dy[i] * l.b / 2;
			x[i] = l.x + px * c - py * s;
			y[i] = l.y + px * s + py * c;
		}
		for (int i = 0; i < 4; i++) Line(x[i], y[i], x[(i + 1) % 4], y[(i + 1) % 4], l.z);
	}

	void Tick()
	{
		Load();
		// leaving the ped lists ends "Select Ped For This Account"
		if (pedFor && Menu::currentsub != SUB::SPOONER_SPAWN_PED && Menu::SetSub_delayed != SUB::SPOONER_SPAWN_PED
			&& std::find(std::begin(Menu::currentsub_ar), std::end(Menu::currentsub_ar), SUB::SPOONER_SPAWN_PED) == std::end(Menu::currentsub_ar))
			pedFor = 0;
		if (Menu::currentsub == SUB::ACCOUNT_LAND_NEW) Draw(draft);
		if (Menu::currentsub == SUB::ACCOUNT_LAND && landIndex >= 0 && landIndex < static_cast<int>(lands.size())) Draw(lands[landIndex]);

		// show the account name for a few seconds when you switch character
		static unsigned lastModel = 0;
		static int showUntil = 0;
		const unsigned model = GET_ENTITY_MODEL(PLAYER_PED_ID());
		if (model != lastModel) { lastModel = model; showUntil = GET_GAME_TIMER() + 5000; }
		if (enabled && GET_GAME_TIMER() < showUntil)
		{
			const Account* a = Find(CurrentId());
			if (a) Msg(a->name);
		}
	}
}
