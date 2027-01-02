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
#include "..\Scripting\Model.h"
#include "..\Scripting\ModelNames.h"
#include "..\Submenus\VehicleSpawner.h"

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
	static bool loaded = false, registration = false, byId = false, askOnSpawn = true;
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

	// plates and names compare without caring about capitals or spaces at the ends
	static std::string PlateKey(const std::string& s)
	{
		const size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
		if (a == std::string::npos) return "";
		std::string out = s.substr(a, b - a + 1);
		for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
		return out;
	}

	// a model is stored as its spawn name, or as 0x... when picked from a list
	static Hash ModelOf(const std::string& m)
	{
		return m.rfind("0x", 0) == 0 ? static_cast<Hash>(std::strtoul(m.c_str(), nullptr, 16)) : GET_HASH_KEY(m);
	}
	static std::string HexOf(Hash model)
	{
		std::ostringstream s;
		s << "0x" << std::hex << model;
		return s.str();
	}
	static std::string NameOf(const std::string& m) { return GTAmodel::Model(ModelOf(m)).VehicleDisplayName(true); }

	// spawn name, full car name or part of the car name; "" = no such car
	static std::string Resolve(const std::string& text)
	{
		const std::string key = PlateKey(text);
		if (key.empty()) return "";
		const Hash direct = GET_HASH_KEY(text);
		if (IS_MODEL_IN_CDIMAGE(direct) && IS_MODEL_A_VEHICLE(direct)) return text;
		for (const auto& m : g_vehHashes)
			if (PlateKey(m.VehicleDisplayName(true)) == key) return HexOf(m.hash);
		for (const auto& m : g_vehHashes)
			if (PlateKey(m.VehicleDisplayName(true)).find(key) != std::string::npos) return HexOf(m.hash);
		return "";
	}

	// a saved car of this model: by plate if a plate is given, else by registration name
	static int FindCar(Hash model, const std::string& plate, const std::string& owner)
	{
		for (size_t i = 0; i < cars.size(); i++)
		{
			if (ModelOf(cars[i].model) != model) continue;
			if (!PlateKey(plate).empty() ? PlateKey(cars[i].plate) == PlateKey(plate)
				: !PlateKey(owner).empty() && PlateKey(cars[i].owner) == PlateKey(owner)) return static_cast<int>(i);
		}
		return -1;
	}

	static bool PlateTaken(const std::string& plate, Hash model)
	{
		for (const auto& c : cars)
			if (ModelOf(c.model) != model && PlateKey(c.plate) == PlateKey(plate)) return true;
		return false;
	}

	static void Save()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "delivery.txt");
		f << "set\t" << registration << "\t" << byId << "\n";
		f << "mins\t" << repairMins << "\t" << washMins << "\n";
		f << "ask\t" << askOnSpawn << "\n";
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
			if (a.size() == 2 && a[0] == "ask") askOnSpawn = a[1] == "1";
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

	// ---------- showroom ----------
	struct Colour { const char* name; int index; };
	// metallic paints
	static const Colour colours[] = {
		{ "Black", 0 },
		{ "Graphite", 1 },
		{ "Black Steel", 2 },
		{ "Dark Steel", 3 },
		{ "Silver", 4 },
		{ "Bluish Silver", 5 },
		{ "Rolled Steel", 6 },
		{ "Shadow Silver", 7 },
		{ "Stone Silver", 8 },
		{ "Midnight Silver", 9 },
		{ "Cast Iron Silver", 10 },
		{ "Anthracite Black", 11 },
		{ "Red", 27 },
		{ "Torino Red", 28 },
		{ "Formula Red", 29 },
		{ "Blaze Red", 30 },
		{ "Grace Red", 31 },
		{ "Garnet Red", 32 },
		{ "Sunset Red", 33 },
		{ "Cabernet Red", 34 },
		{ "Candy Red", 35 },
		{ "Lava Red", 150 },
		{ "Wine Red", 143 },
		{ "Sunrise Orange", 36 },
		{ "Gold", 37 },
		{ "Orange", 38 },
		{ "Bright Orange", 138 },
		{ "Yellow", 88 },
		{ "Race Yellow", 89 },
		{ "Bronze", 90 },
		{ "Dew Yellow", 91 },
		{ "Dark Green", 49 },
		{ "Racing Green", 50 },
		{ "Sea Green", 51 },
		{ "Olive Green", 52 },
		{ "Bright Green", 53 },
		{ "Gasoline Green", 54 },
		{ "Lime Green", 92 },
		{ "Midnight Blue", 141 },
		{ "Galaxy Blue", 61 },
		{ "Dark Blue", 62 },
		{ "Saxon Blue", 63 },
		{ "Blue", 64 },
		{ "Mariner Blue", 65 },
		{ "Harbor Blue", 66 },
		{ "Diamond Blue", 67 },
		{ "Surf Blue", 68 },
		{ "Nautical Blue", 69 },
		{ "Ultra Blue", 70 },
		{ "Racing Blue", 73 },
		{ "Light Blue", 74 },
		{ "Schafter Purple", 71 },
		{ "Spinnaker Purple", 72 },
		{ "Midnight Purple", 142 },
		{ "Bright Purple", 145 },
		{ "Hot Pink", 135 },
		{ "Salmon Pink", 136 },
		{ "Pfister Pink", 137 },
		{ "Feltzer Brown", 94 },
		{ "Creek Brown", 95 },
		{ "Chocolate Brown", 96 },
		{ "Maple Brown", 97 },
		{ "Saddle Brown", 98 },
		{ "Straw Brown", 99 },
		{ "Moss Brown", 100 },
		{ "Bison Brown", 101 },
		{ "Woodbeech Brown", 102 },
		{ "Beechwood Brown", 103 },
		{ "Sienna Brown", 104 },
		{ "Sandy Brown", 105 },
		{ "Bleached Brown", 106 },
		{ "Cream", 107 },
		{ "Ice White", 111 },
		{ "Frost White", 112 },
	};
	static const int colourCount = static_cast<int>(sizeof(colours) / sizeof(colours[0]));
	static const char* tints[] = { "Standard", "Pure Black", "Dark Smoke", "Light Smoke" };

	// chosen in the showroom menu; -1 = not chosen
	static int showColour = -1, showSecond = -1, showTint = 0;
	static bool showEngine = false, showNeon = false;
	static bool pickingSecond = false; // which colour the list is for

	// a new car's order: "SHOW first second tint engine neon"
	static void ApplyShowroom(Vehicle veh, std::istringstream& s)
	{
		int first = -1, second = -1, tint = 0, engine = 0, neon = 0;
		s >> first >> second >> tint >> engine >> neon;
		GTAvehicle v(veh);
		SET_VEHICLE_MOD_KIT(veh, 0);
		if (first >= 0) { v.PrimaryColour_set(first); v.SecondaryColour_set(second >= 0 ? second : first); v.PearlescentColour_set(first); }
		else if (second >= 0) v.SecondaryColour_set(second);
		if (tint > 0) v.WindowTint_set(tint);
		if (engine)
		{
			for (int type : { 11, 12, 13, 15 }) // engine, brakes, transmission, suspension
			{
				const int count = GET_NUM_VEHICLE_MODS(veh, type);
				if (count > 0) SET_VEHICLE_MOD(veh, type, count - 1, false);
			}
			TOGGLE_VEHICLE_MOD(veh, 18, true); // turbo
		}
		if (neon)
		{
			SET_VEHICLE_NEON_COLOUR(veh, 0, 150, 255);
			for (int i = 0; i < 4; i++) SET_VEHICLE_NEON_ENABLED(veh, i, true);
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
		if (look.rfind("SHOW ", 0) == 0) { std::string tag; s >> tag; ApplyShowroom(veh, s); return; }
		auto next = [&s]() { int x = 0; s >> x; return x; };
		GTAvehicle v(veh);
		SET_VEHICLE_MOD_KIT(veh, 0);
		v.WheelType_set(next());
		for (int i = 0; i < 50; i++)
		{
			const int mod = next(), variation = next();
			if (i >= 17 && i <= 22) TOGGLE_VEHICLE_MOD(veh, i, mod);
			else if (mod >= 0) SET_VEHICLE_MOD(veh, i, mod, variation);
			else REMOVE_VEHICLE_MOD(veh, i);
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
		return DOES_ENTITY_EXIST(veh) && GET_ENTITY_MODEL(veh) == ModelOf(c.model)
			&& PlateKey(GET_VEHICLE_NUMBER_PLATE_TEXT(veh)) == PlateKey(c.plate);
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
		const Hash model = ModelOf(c.model);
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

	static bool cancelled = false; // Esc on the last question

	// an empty answer is allowed; Esc sets "cancelled"
	static std::string Ask(const std::string& title, int maxChars)
	{
		std::string s = Game::InputBox("\x01", maxChars, title, "");
		cancelled = s == "\x01";
		if (cancelled) return "";
		for (char& ch : s) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
		return s;
	}

	// the order as a look line; asks for the colour if none was chosen. false = cancelled
	static bool ShowroomOrder(std::string& look)
	{
		int first = showColour >= 0 ? colours[showColour].index : -1;
		// short words for the prompt
		static const char* shortNames[][2] = { { "WHITE", "ICE WHITE" }, { "GREEN", "BRIGHT GREEN" }, { "PURPLE", "BRIGHT PURPLE" },
			{ "PINK", "HOT PINK" }, { "BROWN", "CHOCOLATE BROWN" } };
		std::string title = "Which color do you want to buy? (red, blue, black...)";
		while (showColour < 0)
		{
			std::string answer = PlateKey(Ask(title, 20));
			if (cancelled) return false;
			if (answer.empty()) break; // standard colour
			for (const auto& n : shortNames)
				if (answer == n[0]) answer = n[1];
			for (const auto& c : colours)
				if (PlateKey(c.name) == answer) first = c.index;
			if (first >= 0) break;
			title = "Unknown color. Try: red, blue, black, white, green";
			WAIT(200);
		}
		std::ostringstream s;
		s << "SHOW " << first << ' ' << (showSecond >= 0 ? colours[showSecond].index : -1) << ' '
		  << showTint << ' ' << showEngine << ' ' << showNeon;
		look = s.str();
		return true;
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

	// empty = 0; false if cancelled or not a number
	static bool AskAmount(const std::string& title, int& out)
	{
		const std::string s = Ask(title, 9);
		if (cancelled || s.find_first_not_of("0123456789") != std::string::npos) return false;
		out = std::atoi(s.c_str());
		return true;
	}

	static void Order()
	{
		Car c;
		c.model = typed.empty() ? models[pick] : typed;
		const Hash model = ModelOf(c.model);
		if (!IS_MODEL_IN_CDIMAGE(model) || !IS_MODEL_A_VEHICLE(model)) { Msg("~r~Unknown car model"); return; }
		if (!Waypoint(c.x, c.y)) return;

		// plate and registration name are both optional
		c.plate = Ask("Number plate (empty = none):", 8);
		if (cancelled) return;
		c.owner = Ask("Registration name (empty = none):", 30);
		if (cancelled) return;
		if (registration) { c.id = Ask("Registration ID:", 20); if (cancelled) return; }
		if (byId && c.id.empty()) { c.id = Ask("ID (needed to save by ID):", 20); if (c.id.empty()) return; }

		// your own saved car: it comes back with its changes, free
		const int known = FindCar(model, c.plate, c.owner);
		if (known >= 0)
		{
			Car& k = cars[known];
			const bool exists = k.veh && DOES_ENTITY_EXIST(k.veh);
			if (exists && (k.veh == GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), false) || k.veh == jobVeh)) { Msg("~r~That car is in use"); return; }
			Remember();
			if (exists)
			{
				if (!k.waiting) k.look = CaptureLook(k.veh);
				SET_ENTITY_AS_MISSION_ENTITY(k.veh, true, true);
				DELETE_VEHICLE(&k.veh);
			}
			Release(k.staff);
			k.veh = 0; k.x = c.x; k.y = c.y; k.waiting = true;
			if (!c.owner.empty()) k.owner = c.owner;
			Save();
			Msg("Your saved car is on the way. Go to your waypoint.");
			return;
		}

		const bool ownPlate = !PlateKey(c.plate).empty();
		if (ownPlate && PlateTaken(c.plate, model)) { Msg("~r~Another car has this plate"); return; }
		if (!ownPlate) c.plate = "MY" + std::to_string(GET_RANDOM_INT_IN_RANGE(100000, 999999));
		if (!ShowroomOrder(c.look)) return;
		if (!AskAmount("Car price (empty = free):", c.carPrice)) return;
		if (ownPlate && !AskAmount("Number plate price (empty = free):", c.platePrice)) return;
		const int cost = c.carPrice + c.platePrice;
		const int owner = AccountSystem::FindByName(c.owner);
		int payer = 0;
		if (cost > 0 && !PriceSystem::Pay(cost, owner, &payer)) return;
		Remember();
		AccountSystem::Register(owner ? owner : (payer ? payer : AccountSystem::CurrentId()), c.plate, model, c.carPrice);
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
			if (c.veh == veh || (!c.waiting && PlateKey(c.plate) == PlateKey(old) && ModelOf(c.model) == GET_ENTITY_MODEL(veh))) { rec = &c; break; }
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

	// a sold car must not come back through My Cars or undo
	void Forget(const std::string& plate, unsigned long model)
	{
		Load();
		for (size_t i = cars.size(); i-- > 0;)
			if (ModelOf(cars[i].model) == model && PlateKey(cars[i].plate) == PlateKey(plate))
			{
				Release(cars[i].staff);
				cars.erase(cars.begin() + i);
			}
		undoStack.clear();
		redoStack.clear();
		Save();
	}

	void AddCarOption(const std::string& text, unsigned long model)
	{
		bool pressed = false;
		AddOption(text, pressed);
		if (!pressed) return;
		typed = HexOf(model);
		Order();
	}

	void Sub_AllCars()
	{
		namespace cat = sub::SpawnVehicle_catind;
		AddTitle("Choose Car");
		AddOption("Favourites", null, nullFunc, SUB::SPAWNVEHICLE_FAVOURITES);
		static const char* titles[] = { "Super", "Sports", "Sports Classics", "Coupes", "Muscle", "Offroad", "SUVs", "Sedans", "Compacts",
			"Pickups", "Vans", "Trucks", "Services", "Trailers", "Trains", "Emergency", "Motorcycles", "Bicycles", "Planes", "Helicopters", "Boats", "Others" };
		for (int i = cat::SUPER; i <= cat::OTHER; i++) cat::AddvcatOption_(titles[i], static_cast<UINT8>(i));
	}

	void SpawnSettingRow()
	{
		Load();
		bool on = false, off = false;
		AddTickol("Ask Plate & Registration Name", askOnSpawn, on, off, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		if (on || off) { askOnSpawn = !askOnSpawn; Save(); }
	}

	// same plate / registration name as a saved car of this model = its changes come back, otherwise a new car
	void AskIdentity(int veh)
	{
		Load();
		if (!askOnSpawn || !DOES_ENTITY_EXIST(veh)) return;
		std::string plate = Ask("Number plate (empty = none):", 8);
		if (cancelled) return;
		const std::string owner = Ask("Registration name (empty = none):", 30);
		if (cancelled || (PlateKey(plate).empty() && PlateKey(owner).empty()) || !DOES_ENTITY_EXIST(veh)) return;

		const Hash model = GET_ENTITY_MODEL(veh);
		const int known = FindCar(model, plate, owner);
		if (known < 0 && !PlateKey(plate).empty() && PlateTaken(plate, model)) { Msg("~r~Another car has this plate"); return; }
		if (known >= 0)
		{
			Car& k = cars[known];
			Release(k.staff);
			SET_VEHICLE_NUMBER_PLATE_TEXT(veh, k.plate.c_str());
			ApplyLook(veh, k.look);
			k.veh = veh;
			k.waiting = false;
			if (!owner.empty()) k.owner = owner;
			plate = k.plate;
		}
		else
		{
			if (PlateKey(plate).empty()) plate = GET_VEHICLE_NUMBER_PLATE_TEXT(veh);
			else SET_VEHICLE_NUMBER_PLATE_TEXT(veh, plate.c_str());
			Car c;
			c.plate = plate; c.owner = owner; c.model = HexOf(model);
			c.veh = veh; c.waiting = false;
			c.look = CaptureLook(veh);
			cars.push_back(c);
		}
		const int account = AccountSystem::FindByName(owner);
		if (account) AccountSystem::Register(account, plate, model, 0);
		Save();
		Msg(known >= 0 ? "~g~Your saved car: " + PlateKey(plate) : "~g~New car saved: " + PlateKey(plate));
	}

	void Sub_Showroom()
	{
		Load();
		bool first = false, second = false, tint = false, engine = false, neon = false, car = false, all = false, order = false, reset = false;

		AddTitle("Showroom");
		AddOption("Car: " + NameOf(typed.empty() ? std::string(models[pick]) : typed), car);
		AddOption("Choose From All Cars", all, nullFunc, SUB::DELIVERY_CARS);
		AddOption(std::string("Color: ") + (showColour < 0 ? "Ask Me" : colours[showColour].name), first, nullFunc, SUB::DELIVERY_COLOURS);
		AddOption(std::string("Second Color: ") + (showSecond < 0 ? "Same" : colours[showSecond].name), second, nullFunc, SUB::DELIVERY_COLOURS);
		AddOption(std::string("Window Tint: ") + tints[showTint], tint);
		AddOption(std::string("Full Engine Upgrade: ") + (showEngine ? "On" : "Off"), engine);
		AddOption(std::string("Neon Lights: ") + (showNeon ? "On" : "Off"), neon);
		AddOption("Reset Changes", reset);
		AddOption("Order To Waypoint", order);

		if (car) { typed.clear(); pick = (pick + 1) % static_cast<int>(sizeof(models) / sizeof(models[0])); }
		if (first || second) pickingSecond = second;
		if (tint) showTint = (showTint + 1) % 4;
		if (engine) showEngine = !showEngine;
		if (neon) showNeon = !showNeon;
		if (reset) { showColour = showSecond = -1; showTint = 0; showEngine = showNeon = false; }
		if (order) Order();
	}

	void Sub_Colours()
	{
		int& chosen = pickingSecond ? showSecond : showColour;
		AddTitle(pickingSecond ? "Second Color" : "Metallic Color");
		for (int i = -1; i < colourCount; i++)
		{
			bool pressed = false;
			const std::string name = i >= 0 ? colours[i].name : pickingSecond ? "Same" : "Ask Me";
			AddOption(name + (chosen == i ? " (selected)" : ""), pressed);
			if (pressed) { chosen = i; Msg("Selected: " + name); }
		}
	}

	void Sub_Menu()
	{
		Load();
		bool all = false, next = false, type = false, order = false, reg = false, key = false, repair = false, wash = false, repairTime = false, washTime = false, stop = false, undo = false, redo = false;

		AddTitle("Delivery & Service");
		AddOption("Order From Showroom", null, nullFunc, SUB::DELIVERY_SHOWROOM);
		AddOption("Car: " + NameOf(typed.empty() ? std::string(models[pick]) : typed), next);
		AddOption("Choose From All Cars", all, nullFunc, SUB::DELIVERY_CARS);
		AddOption("Type Car Name & Deliver", type);
		AddOption("Deliver New Car To Waypoint", order);
		AddTickol("Also Ask Registration ID", registration, reg, reg, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		AddOption(std::string("Save Car By: ") + (byId ? "ID" : "Number Plate"), key);
		AddOption("Sell My Car", null, nullFunc, SUB::SELLCAR);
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
			AddOption((byId && !c.id.empty() ? c.id : c.plate) + (c.owner.empty() ? "" : " (" + c.owner + ")") + " - " + NameOf(c.model) + (c.waiting ? " (waiting)" : ""), pressed);
			if (pressed) again = static_cast<int>(i);
		}

		if (undo) { Step(undoStack, redoStack); return; }
		if (redo) { Step(redoStack, undoStack); return; }
		if (next) { typed.clear(); pick = (pick + 1) % static_cast<int>(sizeof(models) / sizeof(models[0])); }
		if (type)
		{
			const std::string name = Ask("Car name:", 30);
			if (!name.empty())
			{
				const std::string found = Resolve(name);
				if (found.empty()) Msg("~r~No car with this name");
				else { typed = found; Order(); }
			}
		}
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
			std::string plate = Ask("Number plate (empty = same plate):", 8);
			if (cancelled) return;
			if (PlateKey(plate).empty()) plate = c.plate;
			const bool changed = PlateKey(plate) != PlateKey(c.plate);
			int carPrice = c.carPrice, platePrice = c.platePrice;
			std::string newLook;
			if (changed)
			{
				for (size_t i = 0; i < cars.size(); i++)
					if (static_cast<int>(i) != again && PlateKey(cars[i].plate) == PlateKey(plate)) { Msg("~r~Another car has this plate"); return; }
				// records saved before prices were remembered: ask once
				if (carPrice <= 0 && !AskAmount("Car price:", carPrice)) return;
				if (platePrice <= 0 && !AskAmount("Number plate price:", platePrice)) return;
				if (!ShowroomOrder(newLook)) return;
				const int cost = carPrice + platePrice;
				if (cost > 0 && !PriceSystem::Pay(cost, AccountSystem::OwnerOf(c.plate, ModelOf(c.model)))) return;
				AccountSystem::Replate(c.plate, ModelOf(c.model), plate);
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
			if (changed) { c.plate = plate; c.carPrice = carPrice; c.platePrice = platePrice; c.look = newLook; } // new plate = paid as a new, standard car
			Save();
			Msg("Delivery ordered. Go to your waypoint.");
		}
	}
}
