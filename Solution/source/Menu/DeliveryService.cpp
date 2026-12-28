#include "DeliveryService.h"
#include "PriceSystem.h"
#include "Menu.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Natives\natives2.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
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
			  << c.x << "\t" << c.y << "\t" << c.waiting << "\n";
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
			if (a.size() != 8 || a[0] != "car") continue;
			Car c;
			c.plate = a[1]; c.id = a[2]; c.owner = a[3]; c.model = a[4];
			c.x = static_cast<float>(std::atof(a[5].c_str()));
			c.y = static_cast<float>(std::atof(a[6].c_str()));
			c.waiting = a[7] == "1";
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

	static void Order()
	{
		Car c;
		c.model = typed.empty() ? models[pick] : typed;
		const Hash model = GET_HASH_KEY(c.model);
		if (!IS_MODEL_IN_CDIMAGE(model) || !IS_MODEL_A_VEHICLE(model)) { Msg("~r~Unknown car model"); return; }
		if (!Waypoint(c.x, c.y)) return;
		c.plate = Ask("Number plate:", 9);
		if (c.plate.empty()) return;
		const std::string price = Ask("Number plate price:", 9);
		if (price.empty() || price.find_first_not_of("0123456789") != std::string::npos) return;
		if (registration) c.owner = Ask("Registration name:", 30);
		if (registration || byId) c.id = Ask("Registration ID:", 20);
		if (byId && c.id.empty()) { Msg("~r~An ID is needed to save by ID"); return; }
		const int cost = std::atoi(price.c_str());
		if (cost > 0 && !PriceSystem::Pay(cost)) return;
		Remember();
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
			// remove the old copy unless you are sitting in it
			if (c.veh && DOES_ENTITY_EXIST(c.veh))
			{
				if (c.veh == GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), false) || c.veh == jobVeh) { Msg("~r~That car is in use"); return; }
				SET_ENTITY_AS_MISSION_ENTITY(c.veh, true, true);
				DELETE_VEHICLE(&c.veh);
			}
			Remember();
			Release(c.staff);
			c.veh = 0; c.x = x; c.y = y; c.waiting = true;
			Save();
			Msg("Delivery ordered. Go to your waypoint.");
		}
	}
}
