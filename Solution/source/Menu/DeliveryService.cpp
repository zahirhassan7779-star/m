#include "DeliveryService.h"
#include "PriceSystem.h"
#include "AccountSystem.h"
#include "Menu.h"
#include "Routine.h"
#include "..\Scripting\GTAvehicle.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Natives\natives2.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace DeliveryService
{
	struct Car
	{
		std::string plate, id, owner, model;
		float x = 0, y = 0;
		int platePrice = 0;
		int carPrice = 0;
		std::string look;     // colours and mods, saved while the car exists
		bool waiting = true;  // not collected yet
		Vehicle veh = 0;      // runtime only
		Ped staff[3] = { 0, 0, 0 };
	};

	static std::vector<Car> cars;
	static bool loaded = false, registration = false, byId = false;
	static const char* models[] = { "sultan", "buffalo", "dominator", "comet2", "adder", "zentorno", "baller", "granger", "bati" };
	static int pick = 0;
	static std::string typed;

	// repair / wash in progress
	static Vehicle jobVeh = 0;
	static Ped workers[3] = { 0, 0, 0 };
	static int jobEnd = 0;
	static bool jobWash = false;
	static int repairMins = 1, washMins = 1;

	static std::string Folder() { return ExePathA(true) + "scripts\\CarGarage\\"; }
	static void Msg(const std::string& s) { Game::Print::PrintBottomCentre(s); }

	static void Save()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "delivery.txt");
		f << "set\t" << registration << "\t" << byId << "\n";
		f << "mins\t" << repairMins << "\t" << washMins << "\n";
		for (const auto& c : cars)
			f << "car\t" << c.plate << "\t" << c.id << "\t" << c.owner << "\t" << c.model << "\t"
			  << c.x << "\t" << c.y << "\t" << c.waiting << "\t" << c.platePrice << "\t" << c.carPrice << "\t" << c.look << "\n";
	}

	static void Load()
	{
		if (loaded) return;
		loaded = true;
		std::ifstream f(Folder() + "delivery.txt");
		std::string line, part;
		while (std::getline(f, line))
		{
			std::vector<std::string> a;
			std::stringstream ss(line);
			while (std::getline(ss, part, '\t')) a.push_back(part);
			if (a.size() == 3 && a[0] == "set") { registration = a[1] == "1"; byId = a[2] == "1"; }
			if (a.size() == 3 && a[0] == "mins") { repairMins = std::atoi(a[1].c_str()); washMins = std::atoi(a[2].c_str()); }
			if (a.size() < 8 || a.size() > 11 || a[0] != "car") continue; // 8 and 9 = old records without all prices
			Car c;
			c.plate = a[1]; c.id = a[2]; c.owner = a[3]; c.model = a[4];
			c.x = static_cast<float>(std::atof(a[5].c_str()));
			c.y = static_cast<float>(std::atof(a[6].c_str()));
			c.waiting = a[7] == "1";
			if (a.size() >= 9) c.platePrice = std::atoi(a[8].c_str());
			if (a.size() >= 10) c.carPrice = std::atoi(a[9].c_str());
			if (a.size() == 11) c.look = a[10];
			cars.push_back(c);
		}
	}

	static bool LoadModel(Hash model)
	{
		REQUEST_MODEL(model);
		for (int i = 0; i < 200 && !HAS_MODEL_LOADED(model); i++) WAIT(10);
		return HAS_MODEL_LOADED(model) != 0;
	}

	// a worker standing near the car, facing it, playing a scenario
	static Ped SpawnWorker(Vehicle veh, float dx, float dy, const char* scenario)
	{
		const Hash model = GET_HASH_KEY("s_m_m_autoshop_01");
		if (!LoadModel(model)) return 0;
		const Vector3 car = GET_ENTITY_COORDS(veh, 1);
		const Vector3 p = GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(veh, dx, dy, 0.0f);
		const float heading = GET_HEADING_FROM_VECTOR_2D(car.x - p.x, car.y - p.y);
		Ped ped = CREATE_PED(4, model, p.x, p.y, p.z - 0.5f, heading, false, true);
		SET_MODEL_AS_NO_LONGER_NEEDED(model);
		if (!DOES_ENTITY_EXIST(ped)) return 0;
		SET_ENTITY_AS_MISSION_ENTITY(ped, true, true);
		SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, true);
		TASK_START_SCENARIO_IN_PLACE(ped, scenario, 0, true);
		return ped;
	}

	static void Release(Ped (&peds)[3])
	{
		for (Ped& ped : peds)
		{
			if (ped && DOES_ENTITY_EXIST(ped))
			{
				CLEAR_PED_TASKS(ped);
				TASK_WANDER_STANDARD(ped, 10.0f, 10);
				SET_PED_AS_NO_LONGER_NEEDED(&ped);
			}
			ped = 0;
		}
	}

	// ---------- colours and mods ----------
	// one line of numbers, always written and read in the same order
	static std::string CaptureLook(Vehicle veh)
	{
		GTAvehicle v(veh);
		std::ostringstream s;
		SET_VEHICLE_MOD_KIT(veh, 0);
		s << v.WheelType_get() << ' ';
		for (int i = 0; i < 50; i++)
		{
			if (i >= 17 && i <= 22) s << (IS_TOGGLE_MOD_ON(veh, i) ? 1 : 0) << " 0 ";
			else s << GET_VEHICLE_MOD(veh, i) << ' ' << (GET_VEHICLE_MOD_VARIATION(veh, i) ? 1 : 0) << ' ';
		}
		s << v.PrimaryColour_get() << ' ' << v.SecondaryColour_get() << ' ' << v.PearlescentColour_get() << ' ' << v.RimColour_get() << ' ';
		const bool custom1 = v.IsPrimaryColorCustom(), custom2 = v.IsSecondaryColorCustom();
		const RgbS c1 = v.CustomPrimaryColour_get(), c2 = v.CustomSecondaryColour_get(), smoke = v.TyreSmokeColour_get();
		s << custom1 << ' ' << (int)c1.R << ' ' << (int)c1.G << ' ' << (int)c1.B << ' ';
		s << custom2 << ' ' << (int)c2.R << ' ' << (int)c2.G << ' ' << (int)c2.B << ' ';
		s << (int)smoke.R << ' ' << (int)smoke.G << ' ' << (int)smoke.B << ' ';
		s << v.InteriorColour_get() << ' ' << v.DashboardColour_get() << ' ' << v.HeadlightColour_get() << ' ';
		s << v.Livery_get() << ' ' << v.WindowTint_get() << ' ' << v.NumberPlateTextIndex_get() << ' ' << v.CanTyresBurst_get() << ' ';
		int r = 0, g = 0, b = 0;
		GET_VEHICLE_NEON_COLOUR(veh, &r, &g, &b);
		s << r << ' ' << g << ' ' << b << ' ';
		for (int i = 0; i < 4; i++) s << (GET_VEHICLE_NEON_ENABLED(veh, i) ? 1 : 0) << ' ';
		for (int i = 1; i <= 14; i++) s << (DOES_EXTRA_EXIST(veh, i) && IS_VEHICLE_EXTRA_TURNED_ON(veh, i) ? 1 : 0) << ' ';
		s << (g_multList_rpm.count(veh) ? g_multList_rpm[veh] : 0.0f) << ' ';
		s << (g_multList_torque.count(veh) ? g_multList_torque[veh] : 0.0f) << ' ';
		s << (g_multList_maxSpeed.count(veh) ? g_multList_maxSpeed[veh] : 0.0f) << ' ';
		const std::string sound = get_vehicle_engine_sound_name(v);
		s << (sound.empty() ? "-" : sound);
		return s.str();
	}

	static void ApplyLook(Vehicle veh, const std::string& look)
	{
		if (look.empty()) return;
		std::istringstream s(look);
		auto next = [&s]() { int x = 0; s >> x; return x; };
		GTAvehicle v(veh);
		SET_VEHICLE_MOD_KIT(veh, 0);
		v.WheelType_set(next());
		for (int i = 0; i < 50; i++)
		{
			const int mod = next(), variation = next();
			if (i >= 17 && i <= 22) TOGGLE_VEHICLE_MOD(veh, i, mod);
			else if (mod >= 0) SET_VEHICLE_MOD(veh, i, mod, variation);
		}
		const int primary = next(), secondary = next(), pearl = next(), rim = next();
		v.PrimaryColour_set(primary);
		v.SecondaryColour_set(secondary);
		v.PearlescentColour_set(pearl);
		v.RimColour_set(rim);
		for (int k = 0; k < 2; k++)
		{
			const int on = next(), r = next(), g = next(), b = next();
			if (!on) continue;
			if (k == 0) v.CustomPrimaryColour_set((BYTE)r, (BYTE)g, (BYTE)b);
			else v.CustomSecondaryColour_set((BYTE)r, (BYTE)g, (BYTE)b);
		}
		const int sr = next(), sg = next(), sb = next();
		v.TyreSmokeColour_set((BYTE)sr, (BYTE)sg, (BYTE)sb);
		v.InteriorColour_set(next());
		v.DashboardColour_set(next());
		v.HeadlightColour_set(next());
		const int livery = next();
		if (livery >= 0) v.Livery_set(livery);
		v.WindowTint_set(next());
		v.NumberPlateTextIndex_set(next());
		v.CanTyresBurst_set(next() != 0);
		const int nr = next(), ng = next(), nb = next();
		SET_VEHICLE_NEON_COLOUR(veh, nr, ng, nb);
		for (int i = 0; i < 4; i++) SET_VEHICLE_NEON_ENABLED(veh, i, next());
		for (int i = 1; i <= 14; i++)
		{
			const int on = next();
			if (DOES_EXTRA_EXIST(veh, i)) SET_VEHICLE_EXTRA(veh, i, !on); // the native takes "disable"
		}
		float rpm = 0, torque = 0, top = 0;
		std::string sound;
		s >> rpm >> torque >> top >> sound;
		if (rpm > 0) { MODIFY_VEHICLE_TOP_SPEED(veh, rpm); g_multList_rpm[veh] = rpm; }
		if (torque > 0) { SET_VEHICLE_CHEAT_POWER_INCREASE(veh, torque); g_multList_torque[veh] = torque; }
		if (top > 0) { SET_ENTITY_MAX_SPEED(veh, top); g_multList_maxSpeed[veh] = top; }
		if (!sound.empty() && sound != "-") set_vehicle_engine_sound_name(v, sound);
	}

	static bool IsRecordedCar(const Car& c, Vehicle veh)
	{
		return DOES_ENTITY_EXIST(veh) && GET_ENTITY_MODEL(veh) == GET_HASH_KEY(c.model)
			&& _stricmp(GET_VEHICLE_NUMBER_PLATE_TEXT(veh), c.plate.c_str()) == 0;
	}

	// once a second: remember how collected cars look now
	static void TrackLooks()
	{
		static int nextAt = 0;
		if (GET_GAME_TIMER() < nextAt) return;
		nextAt = GET_GAME_TIMER() + 1000;
		const Vehicle mine = GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), true);
		bool changed = false;
		for (auto& c : cars)
		{
			if (c.waiting) continue;
			// after a game restart, find the car again when you sit in it
			if ((!c.veh || !DOES_ENTITY_EXIST(c.veh)) && IS_PED_IN_ANY_VEHICLE(PLAYER_PED_ID(), 0) && IsRecordedCar(c, mine))
			{
				c.veh = mine;
				ApplyLook(mine, c.look);
			}
			if (!c.veh || !DOES_ENTITY_EXIST(c.veh) || c.veh != mine) continue;
			const std::string look = CaptureLook(c.veh);
			if (look != c.look) { c.look = look; changed = true; }
		}
		if (changed) Save();
	}

	// the car is created once the player is near, so the ground there is loaded
	static void Spawn(Car& c, float nearZ)
	{
		const Hash model = GET_HASH_KEY(c.model);
		if (!LoadModel(model)) return;
		Vector3_t node;
		float heading = 0.0f;
		if (!GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(c.x, c.y, nearZ, &node, &heading, 1, 3.0f, 0.0f)) return;
		c.veh = CREATE_VEHICLE(model, node.x, node.y, node.z, heading, false, true, false);
		SET_MODEL_AS_NO_LONGER_NEEDED(model);
		if (!DOES_ENTITY_EXIST(c.veh)) return;
		SET_ENTITY_AS_MISSION_ENTITY(c.veh, true, true);
		SET_VEHICLE_ON_GROUND_PROPERLY(c.veh, 5.0f);
		SET_VEHICLE_NUMBER_PLATE_TEXT(c.veh, c.plate.c_str());
		SET_VEHICLE_DIRT_LEVEL(c.veh, 0.0f);
		ApplyLook(c.veh, c.look);
		c.staff[0] = SpawnWorker(c.veh, -2.0f, 1.5f, "WORLD_HUMAN_CLIPBOARD");
		c.staff[1] = SpawnWorker(c.veh, -2.0f, -1.0f, "WORLD_HUMAN_STAND_IMPATIENT");
		c.staff[2] = SpawnWorker(c.veh, 2.0f, 0.5f, "WORLD_HUMAN_SMOKING");
	}

	static std::string Ask(const std::string& title, int maxChars)
	{
		std::string s = Game::InputBox("", maxChars, title, "");
		for (char& ch : s) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
		return s;
	}

	static bool Waypoint(float& x, float& y)
	{
		const Blip blip = GET_FIRST_BLIP_INFO_ID(8);
		if (!DOES_BLIP_EXIST(blip)) { Msg("~r~Set a waypoint on the map first"); return false; }
		const Vector3 p = GET_BLIP_INFO_ID_COORD(blip);
		x = p.x; y = p.y;
		return true;
	}

	// undo / redo of the car list (kept until the game closes, money is not refunded)
	static std::vector<std::vector<Car>> undoStack, redoStack;

	static void Remember()
	{
		undoStack.push_back(cars);
		redoStack.clear();
	}

	static void Step(std::vector<std::vector<Car>>& from, std::vector<std::vector<Car>>& to)
	{
		if (from.empty()) { Msg("Nothing left"); return; }
		to.push_back(cars);
		std::vector<Car> target = from.back();
		from.pop_back();
		for (auto& t : target)
		{
			t.veh = 0;
			for (Ped& p : t.staff) p = 0;
			// an already collected car keeps its link to the vehicle in the world
			for (const auto& c : cars)
				if (!t.waiting && !c.waiting && c.plate == t.plate && c.model == t.model) t.veh = c.veh;
		}
		for (auto& c : cars)
		{
			Release(c.staff);
			if (c.waiting && c.veh && DOES_ENTITY_EXIST(c.veh) && c.veh != GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), false) && c.veh != jobVeh)
				DELETE_VEHICLE(&c.veh);
		}
		cars = target;
		Save();
	}

	// false if cancelled or not a number
	static bool AskAmount(const std::string& title, int& out)
	{
		const std::string s = Ask(title, 9);
		if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return false;
		out = std::atoi(s.c_str());
		return true;
	}

	static void Order()
	{
		Car c;
		c.model = typed.empty() ? models[pick] : typed;
		const Hash model = GET_HASH_KEY(c.model);
		if (!IS_MODEL_IN_CDIMAGE(model) || !IS_MODEL_A_VEHICLE(model)) { Msg("~r~Unknown car model"); return; }
		if (!Waypoint(c.x, c.y)) return;
		c.plate = Ask("Number plate:", 9);
		if (c.plate.empty()) return;
		if (!AskAmount("Car price:", c.carPrice)) return;
		if (!AskAmount("Number plate price:", c.platePrice)) return;
		if (registration) c.owner = Ask("Registration name:", 30);
		if (registration || byId) c.id = Ask("Registration ID:", 20);
		if (byId && c.id.empty()) { Msg("~r~An ID is needed to save by ID"); return; }
		const int cost = c.carPrice + c.platePrice;
		const int owner = AccountSystem::FindByName(c.owner);
		int payer = 0;
		if (cost > 0 && !PriceSystem::Pay(cost, owner, &payer)) return;
		Remember();
		AccountSystem::Register(owner ? owner : (payer ? payer : AccountSystem::CurrentId()), c.plate, GET_HASH_KEY(c.model), c.carPrice);
		// same plate (or same ID) replaces the old record
		for (size_t i = 0; i < cars.size(); i++)
		{
			if (byId ? cars[i].id != c.id : cars[i].plate != c.plate) continue;
			Release(cars[i].staff);
			cars.erase(cars.begin() + i);
			break;
		}
		cars.push_back(c);
		Save();
		Msg("Delivery ordered. Go to your waypoint.");
	}

	// plates compare without caring about capitals or spaces at the ends
	static std::string PlateKey(const std::string& s)
	{
		const size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
		if (a == std::string::npos) return "";
		std::string out = s.substr(a, b - a + 1);
		for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
		return out;
	}

	static void AskMinutes(int& mins)
	{
		const std::string s = Ask("Time in minutes:", 4);
		if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return;
		const int v = std::atoi(s.c_str());
		if (v < 1) { Msg("~r~Enter at least 1 minute"); return; }
		mins = v;
		Save();
	}

	static void StartJob(bool wash)
	{
		if (jobVeh) { Msg("~y~Workers are already busy"); return; }
		if (!PriceSystem::AtStation()) { Msg("~r~Go to a marked service station"); return; }
		const Vehicle veh = GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), true);
		if (!DOES_ENTITY_EXIST(veh)) { Msg("~r~Bring a car first"); return; }
		if (IS_PED_IN_ANY_VEHICLE(PLAYER_PED_ID(), 0)) { Msg("~y~Step out of the car first"); return; }
		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1), car = GET_ENTITY_COORDS(veh, 1);
		if ((me.x - car.x) * (me.x - car.x) + (me.y - car.y) * (me.y - car.y) > 100.0f) { Msg("~r~Stand near your car"); return; }

		jobVeh = veh;
		jobWash = wash;
		jobEnd = GET_GAME_TIMER() + (wash ? washMins : repairMins) * 60000;
		SET_VEHICLE_ENGINE_ON(veh, false, true, true);
		FREEZE_ENTITY_POSITION(veh, true);
		if (wash)
		{
			workers[0] = SpawnWorker(veh, -1.6f, 0.8f, "WORLD_HUMAN_MAID_CLEAN");
			workers[1] = SpawnWorker(veh, 1.6f, -0.8f, "WORLD_HUMAN_MAID_CLEAN");
			workers[2] = SpawnWorker(veh, 0.0f, -3.0f, "WORLD_HUMAN_MAID_CLEAN");
		}
		else
		{
			SET_VEHICLE_DOOR_OPEN(veh, 4, false, false); // bonnet
			workers[0] = SpawnWorker(veh, 0.0f, 3.0f, "WORLD_HUMAN_HAMMERING");
			workers[1] = SpawnWorker(veh, -1.6f, -1.0f, "WORLD_HUMAN_VEHICLE_MECHANIC");
			workers[2] = SpawnWorker(veh, 1.6f, -1.0f, "WORLD_HUMAN_WELDING");
		}
		Msg(wash ? "Washing..." : "Repairing...");
	}

	static void TickJob()
	{
		if (!jobVeh) return;
		if (!DOES_ENTITY_EXIST(jobVeh)) { Release(workers); jobVeh = 0; return; }
		if (GET_GAME_TIMER() < jobEnd) return;
		if (jobWash) SET_VEHICLE_DIRT_LEVEL(jobVeh, 0.0f);
		else { SET_VEHICLE_FIXED(jobVeh); SET_VEHICLE_DOOR_SHUT(jobVeh, 4, false); }
		FREEZE_ENTITY_POSITION(jobVeh, false);
		Release(workers);
		jobVeh = 0;
		Msg(jobWash ? "~g~Car washed" : "~g~Car repaired");
	}

	void Tick()
	{
		Load();
		TickJob();
		TrackLooks();
		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
		for (auto& c : cars)
		{
			if (!c.waiting) continue;
			const float d = (c.x - me.x) * (c.x - me.x) + (c.y - me.y) * (c.y - me.y);
			if (c.veh && !DOES_ENTITY_EXIST(c.veh)) { Release(c.staff); c.veh = 0; }
			if (!c.veh) { if (d < 150.0f * 150.0f) Spawn(c, me.z); continue; }
			const Vector3 car = GET_ENTITY_COORDS(c.veh, 1);
			const float dx = car.x - me.x, dy = car.y - me.y, dz = car.z - me.z;
			if (dx * dx + dy * dy + dz * dz > 4.0f * 4.0f) continue;
			c.waiting = false;
			Release(c.staff);
			SET_ENTITY_AS_MISSION_ENTITY(c.veh, true, true);
			Save();
			Msg("~g~Delivery received: " + c.plate);
		}
	}

	// plate change from the vehicle's own menu: only the plate price is paid
	bool ChangePlate(int veh, const std::string& plate)
	{
		Load();
		const std::string old = GET_VEHICLE_NUMBER_PLATE_TEXT(veh);
		if (PlateKey(plate) == PlateKey(old)) return true;

		Car* rec = nullptr;
		for (auto& c : cars)
			if (c.veh == veh || (!c.waiting && PlateKey(c.plate) == PlateKey(old) && GET_HASH_KEY(c.model) == GET_ENTITY_MODEL(veh))) { rec = &c; break; }
		for (const auto& c : cars)
			if (&c != rec && PlateKey(c.plate) == PlateKey(plate)) { Msg("~r~Another car has this plate"); return false; }

		int price = rec ? rec->platePrice : 0;
		if (price <= 0 && !AskAmount("Number plate price:", price)) return false;
		if (price > 0 && !PriceSystem::Pay(price, AccountSystem::OwnerOf(old, GET_ENTITY_MODEL(veh)))) return false;
		AccountSystem::Replate(old, GET_ENTITY_MODEL(veh), plate);

		if (rec)
		{
			Remember();
			rec->plate = plate;
			rec->platePrice = price;
			rec->veh = veh;
			Save();
		}
		return true;
	}

	// ---------- pet shop: animals only. Price: Shift+P on the animal ----------
	static std::vector<Ped> pets;

	static void BuyPet(const char* name)
	{
		const Hash model = GET_HASH_KEY(name);
		if (!LoadModel(model)) { Msg("~r~Could not load this animal"); return; }
		const Vector3 p = GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS(PLAYER_PED_ID(), 0.0f, 1.5f, 0.0f);
		Ped pet = CREATE_PED(28, model, p.x, p.y, p.z, 0.0f, false, true);
		SET_MODEL_AS_NO_LONGER_NEEDED(model);
		if (!DOES_ENTITY_EXIST(pet)) return;
		SET_ENTITY_AS_MISSION_ENTITY(pet, true, true);
		SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(pet, true);
		TASK_FOLLOW_TO_OFFSET_OF_ENTITY(pet, PLAYER_PED_ID(), 0.0f, -1.5f, 0.0f, 7.0f, -1, 2.0f, true);
		pets.push_back(pet);
		Msg("~g~Your new pet is here");
	}

	void Sub_Pets()
	{
		static const char* names[] = { "Chop", "Retriever", "German Shepherd", "Husky", "Rottweiler", "Poodle", "Pug", "Westie", "Cat", "Rabbit" };
		static const char* ids[] = { "a_c_chop", "a_c_retriever", "a_c_shepherd", "a_c_husky", "a_c_rottweiler", "a_c_poodle", "a_c_pug", "a_c_westy", "a_c_cat_01", "a_c_rabbit_01" };

		AddTitle("Pet Shop");
		int buy = -1;
		for (int i = 0; i < 10; i++)
		{
			bool pressed = false;
			AddOption(names[i], pressed);
			if (pressed) buy = i;
		}
		if (buy >= 0) BuyPet(ids[buy]);
	}

	void Sub_Menu()
	{
		Load();
		bool next = false, type = false, order = false, reg = false, key = false, repair = false, wash = false, repairTime = false, washTime = false, stop = false, undo = false, redo = false;

		AddTitle("Delivery & Service");
		AddOption(std::string("Car: ") + (typed.empty() ? models[pick] : typed.c_str()), next);
		AddOption("Type Model Name", type);
		AddOption("Deliver New Car To Waypoint", order);
		AddTickol("Ask Registration Name & ID", registration, reg, reg, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddOption(std::string("Save Car By: ") + (byId ? "ID" : "Number Plate"), key);
		AddBreak("Service Station");
		AddOption("Repair Car With Mechanics", repair);
		AddOption("Wash Car", wash);
		AddOption("Repair Time: " + std::to_string(repairMins) + " min", repairTime);
		AddOption("Wash Time: " + std::to_string(washMins) + " min", washTime);
		AddOption("Stop Work", stop);
		AddOption("Undo (" + std::to_string(undoStack.size()) + ")", undo);
		AddOption("Redo (" + std::to_string(redoStack.size()) + ")", redo);
		AddBreak("My Cars (Accept: deliver to waypoint)");
		int again = -1;
		for (size_t i = 0; i < cars.size(); i++)
		{
			bool pressed = false;
			const Car& c = cars[i];
			AddOption((byId && !c.id.empty() ? c.id : c.plate) + " - " + c.model + (c.waiting ? " (waiting)" : ""), pressed);
			if (pressed) again = static_cast<int>(i);
		}

		if (undo) { Step(undoStack, redoStack); return; }
		if (redo) { Step(redoStack, undoStack); return; }
		if (next) { typed.clear(); pick = (pick + 1) % static_cast<int>(sizeof(models) / sizeof(models[0])); }
		if (type) typed = Ask("Car model name:", 30);
		if (order) Order();
		if (reg) { registration = !registration; Save(); }
		if (key) { byId = !byId; Save(); }
		if (repair) StartJob(false);
		if (wash) StartJob(true);
		if (repairTime) AskMinutes(repairMins);
		if (washTime) AskMinutes(washMins);
		if (stop && jobVeh)
		{
			// workers leave, the car stays as it was
			if (DOES_ENTITY_EXIST(jobVeh)) FREEZE_ENTITY_POSITION(jobVeh, false);
			Release(workers);
			jobVeh = 0;
			Msg("Work stopped");
		}
		if (again >= 0)
		{
			Car& c = cars[again];
			float x, y;
			if (!Waypoint(x, y)) return;
			const bool exists = c.veh && DOES_ENTITY_EXIST(c.veh);
			if (exists && (c.veh == GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), false) || c.veh == jobVeh)) { Msg("~r~That car is in use"); return; }

			// same plate = free, a different plate is paid for
			const std::string plate = Ask("Enter your number plate for this car:", 9);
			if (PlateKey(plate).empty()) return;
			const bool changed = PlateKey(plate) != PlateKey(c.plate);
			int carPrice = c.carPrice, platePrice = c.platePrice;
			if (changed)
			{
				for (size_t i = 0; i < cars.size(); i++)
					if (static_cast<int>(i) != again && PlateKey(cars[i].plate) == PlateKey(plate)) { Msg("~r~Another car has this plate"); return; }
				// records saved before prices were remembered: ask once
				if (carPrice <= 0 && !AskAmount("Car price:", carPrice)) return;
				if (platePrice <= 0 && !AskAmount("Number plate price:", platePrice)) return;
				const int cost = carPrice + platePrice;
				if (cost > 0 && !PriceSystem::Pay(cost, AccountSystem::OwnerOf(c.plate, GET_HASH_KEY(c.model)))) return;
				AccountSystem::Replate(c.plate, GET_HASH_KEY(c.model), plate);
			}

			// remove the old copy
			if (exists)
			{
				if (!c.waiting) c.look = CaptureLook(c.veh);
				SET_ENTITY_AS_MISSION_ENTITY(c.veh, true, true);
				DELETE_VEHICLE(&c.veh);
			}
			Remember();
			Release(c.staff);
			c.veh = 0; c.x = x; c.y = y; c.waiting = true;
			if (changed) { c.plate = plate; c.carPrice = carPrice; c.platePrice = platePrice; c.look.clear(); } // new plate = paid as a new, standard car
			Save();
			Msg("Delivery ordered. Go to your waypoint.");
		}
	}
}
