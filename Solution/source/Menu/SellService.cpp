#include "SellService.h"
#include "PriceSystem.h"
#include "AccountSystem.h"
#include "DeliveryService.h"
#include "Menu.h"
#include "..\Util\ExePath.h"
#include "..\Util\GTAmath.h"
#include "..\Natives\natives2.h"
#include "..\Scripting\Game.h"

#include <Windows.h>
#include <cstdlib>
#include <fstream>
#include <string>

namespace SellService
{
	// NONE -> WAITING (for a message) -> ASKED (buyer wants a meeting point) -> MEETING -> COMING -> WALKING -> OFFER
	enum State { NONE, WAITING, ASKED, MEETING, COMING, WALKING, OFFER };
	static State state = NONE;

	// settings, saved in sell.txt in this order
	static int randomFirst = 1, firstMins = 2, firstMin = 1, firstMax = 5;
	static int newAfterDecline = 1, randomNext = 1, nextMins = 2, nextMin = 1, nextMax = 5;
	static int declinePct = 20, wreckDeclinePct = 100, wreckFrom = 50, lowerPct = 70, maxCut = 30;
	static int* const settings[] = { &randomFirst, &firstMins, &firstMin, &firstMax, &newAfterDecline, &randomNext, &nextMins, &nextMin, &nextMax,
		&declinePct, &wreckDeclinePct, &wreckFrom, &lowerPct, &maxCut };
	static bool loaded = false;

	// the running sale (not kept after the game closes)
	static Vehicle car = 0, buyerCar = 0;
	static Ped buyer = 0;
	static Blip blip = 0;
	static Vector3 meet;
	static int asking = 0, offer = 0, timer = 0;

	static std::string Folder() { return ExePathA(true) + "scripts\\CarGarage\\"; }
	static void Msg(const std::string& s) { Game::Print::PrintBottomCentre(s); }
	static void Phone(const std::string& s) { Game::Print::PrintBottomLeft(s, "Buyer", "Your car", "CHAR_DEFAULT", 1, false, false); }
	static bool Chance(int pct) { return GET_RANDOM_INT_IN_RANGE(0, 100) < pct; }

	static void Save()
	{
		CreateDirectoryA((ExePathA(true) + "scripts").c_str(), nullptr);
		CreateDirectoryA(Folder().c_str(), nullptr);
		std::ofstream f(Folder() + "sell.txt");
		for (const int* v : settings) f << *v << "\n";
	}

	static void Load()
	{
		if (loaded) return;
		loaded = true;
		std::ifstream f(Folder() + "sell.txt");
		int v;
		for (int* s : settings) if (f >> v) *s = v;
	}

	static float Distance(const Vector3& a, const Vector3& b)
	{
		const float x = a.x - b.x, y = a.y - b.y;
		return SQRT(x * x + y * y);
	}

	static void Schedule(bool random, int mins, int low, int high)
	{
		int seconds = mins * 60;
		if (random)
		{
			if (high < low) { const int t = low; low = high; high = t; }
			seconds = GET_RANDOM_INT_IN_RANGE(low * 60, high * 60 + 1);
		}
		timer = GET_GAME_TIMER() + seconds * 1000;
		state = WAITING;
	}

	static void RemoveBlip()
	{
		if (blip && DOES_BLIP_EXIST(blip)) REMOVE_BLIP(&blip);
		blip = 0;
	}

	// the buyer goes back to his car and leaves
	static void SendAway()
	{
		RemoveBlip();
		const bool hasCar = buyerCar && DOES_ENTITY_EXIST(buyerCar);
		if (buyer && DOES_ENTITY_EXIST(buyer))
		{
			if (hasCar)
			{
				SET_PED_INTO_VEHICLE(buyer, buyerCar, -1);
				TASK_VEHICLE_DRIVE_WANDER(buyer, buyerCar, 15.0f, 786603);
			}
			SET_PED_AS_NO_LONGER_NEEDED(&buyer);
		}
		if (hasCar) SET_VEHICLE_AS_NO_LONGER_NEEDED(&buyerCar);
		buyer = 0;
		buyerCar = 0;
	}

	static void Cancel(const std::string& why)
	{
		SendAway();
		if (car && DOES_ENTITY_EXIST(car)) SET_VEHICLE_AS_NO_LONGER_NEEDED(&car);
		car = 0;
		state = NONE;
		if (!why.empty()) Msg(why);
	}

	static void Declined(const std::string& why)
	{
		SendAway();
		Phone(why);
		if (newAfterDecline) Schedule(randomNext != 0, nextMins, nextMin, nextMax);
		else Cancel("");
	}

	// 0 = like new, 100 = destroyed
	static int Damage()
	{
		float health = GET_VEHICLE_BODY_HEALTH(car);
		const float engine = GET_VEHICLE_ENGINE_HEALTH(car);
		if (engine < health) health = engine;
		const int damage = 100 - static_cast<int>(health / 10.0f);
		return damage < 0 ? 0 : damage > 100 ? 100 : damage;
	}

	static void Inspect()
	{
		const int damage = Damage();
		if (damage >= wreckFrom && Chance(wreckDeclinePct)) { Declined("The car is too badly damaged. I do not want it."); return; }
		if (Chance(declinePct)) { Declined("Sorry, I am not interested."); return; }

		int cut = damage / 2; // damage always lowers the price
		if (maxCut > 0 && Chance(lowerPct)) cut += GET_RANDOM_INT_IN_RANGE(1, maxCut + 1);
		if (cut > 95) cut = 95;
		offer = static_cast<int>(static_cast<long long>(asking) * (100 - cut) / 100);
		state = OFFER;
		Phone("My offer is $" + std::to_string(offer) + ". Accept or reject in Sell My Car.");
	}

	static void SpawnBuyer()
	{
		const Hash pedModel = GET_HASH_KEY("a_m_y_business_02"), carModel = GET_HASH_KEY("sultan");
		REQUEST_MODEL(pedModel);
		REQUEST_MODEL(carModel);
		if (!HAS_MODEL_LOADED(pedModel) || !HAS_MODEL_LOADED(carModel)) return; // try again next frame

		Vector3_t node;
		float heading = 0.0f;
		if (!GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(meet.x + 60.0f, meet.y + 60.0f, meet.z, &node, &heading, 1, 3.0f, 0.0f)) return;
		buyerCar = CREATE_VEHICLE(carModel, node.x, node.y, node.z, heading, false, true, false);
		if (!DOES_ENTITY_EXIST(buyerCar)) return;
		SET_ENTITY_AS_MISSION_ENTITY(buyerCar, true, true);
		buyer = CREATE_PED_INSIDE_VEHICLE(buyerCar, 4, pedModel, -1, false, true);
		SET_MODEL_AS_NO_LONGER_NEEDED(pedModel);
		SET_MODEL_AS_NO_LONGER_NEEDED(carModel);
		if (!DOES_ENTITY_EXIST(buyer)) { DELETE_VEHICLE(&buyerCar); return; }
		SET_ENTITY_AS_MISSION_ENTITY(buyer, true, true);
		SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(buyer, true);
		TASK_VEHICLE_DRIVE_TO_COORD_LONGRANGE(buyer, buyerCar, meet.x, meet.y, meet.z, 15.0f, 786603, 8.0f);
		timer = GET_GAME_TIMER() + 45000; // after this he walks, even if the car got stuck
		state = COMING;
	}

	void Tick()
	{
		Load();
		if (state == NONE) return;
		if (!DOES_ENTITY_EXIST(car) || IS_ENTITY_DEAD(car, false)) { Cancel("~r~Sale cancelled: the car is gone"); return; }
		if (buyer && (!DOES_ENTITY_EXIST(buyer) || IS_ENTITY_DEAD(buyer, false))) { Declined("The buyer is gone."); return; }

		const Vector3 me = GET_ENTITY_COORDS(PLAYER_PED_ID(), 1);
		if (state == WAITING && GET_GAME_TIMER() >= timer)
		{
			state = ASKED;
			Phone("The buyer wants to meet you. Set a waypoint and send it from Sell My Car.");
		}
		else if (state == MEETING && Distance(me, meet) < 120.0f)
		{
			SpawnBuyer();
		}
		else if (state == COMING)
		{
			if (Distance(GET_ENTITY_COORDS(buyerCar, 1), meet) > 15.0f && GET_GAME_TIMER() < timer) return;
			TASK_LEAVE_VEHICLE(buyer, buyerCar, 0);
			timer = 0;
			state = WALKING;
		}
		else if (state == WALKING)
		{
			const Vector3 him = GET_ENTITY_COORDS(buyer, 1), target = GET_ENTITY_COORDS(car, 1);
			if (Distance(me, meet) > 40.0f || Distance(target, meet) > 40.0f) return; // you and your car must be there
			if (Distance(him, target) < 4.0f && Distance(me, him) < 15.0f) { RemoveBlip(); Inspect(); return; }
			if (GET_GAME_TIMER() >= timer && !IS_PED_IN_ANY_VEHICLE(buyer, 0))
			{
				TASK_GO_TO_ENTITY(buyer, car, -1, 2.0f, 1.0f, 2.0f, 0);
				timer = GET_GAME_TIMER() + 5000;
			}
		}
	}

	static void Accept()
	{
		const Ped me = PLAYER_PED_ID();
		if (Distance(GET_ENTITY_COORDS(me, 1), GET_ENTITY_COORDS(car, 1)) > 20.0f) { Msg("~r~Stand near your car"); return; }
		if (IS_PED_IN_ANY_VEHICLE(me, 0)) { Msg("~y~Step out of the car first"); return; }
		if (!PriceSystem::CanReceive()) { Msg("~r~Switch to Michael, Franklin or Trevor, or turn Accounts on"); return; }

		const std::string plate = GET_VEHICLE_NUMBER_PLATE_TEXT(car);
		const Hash model = GET_ENTITY_MODEL(car);
		std::string paid = "you";
		if (AccountSystem::Enabled()) paid = AccountSystem::SellToNpc(plate, model, offer);
		else PriceSystem::Receive(offer);
		DeliveryService::Forget(plate, model);

		SET_PED_INTO_VEHICLE(buyer, car, -1);
		TASK_VEHICLE_DRIVE_WANDER(buyer, car, 15.0f, 786603);
		SET_PED_AS_NO_LONGER_NEEDED(&buyer);
		buyer = 0;
		if (buyerCar && DOES_ENTITY_EXIST(buyerCar)) SET_VEHICLE_AS_NO_LONGER_NEEDED(&buyerCar);
		buyerCar = 0;
		SET_VEHICLE_AS_NO_LONGER_NEEDED(&car);
		car = 0;
		state = NONE;
		Msg("~g~Sold: $" + std::to_string(offer) + " to " + paid);
	}

	static void Number(const std::string& title, int& value, int low, int high)
	{
		bool pressed = false;
		AddOption(title + ": " + std::to_string(value), pressed);
		if (!pressed) return;
		const std::string s = Game::InputBox("", 7U, title + ":", std::to_string(value));
		if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return;
		const int v = std::atoi(s.c_str());
		value = v < low ? low : v > high ? high : v;
		Save();
	}

	static void Toggle(const std::string& title, int& value)
	{
		bool pressed = false;
		AddTickol(title, value != 0, pressed, pressed, TICKOL::BOXTICK, TICKOL::BOXBLANK);
		if (pressed) { value = !value; Save(); }
	}

	static void TimeRows(const std::string& title, int& random, int& mins, int& low, int& high)
	{
		Toggle(title + ": Random Time", random);
		if (!random) Number(title + " After (min)", mins, 0, 600);
		else
		{
			Number(title + " Random From (min)", low, 0, 600);
			Number(title + " Random To (min)", high, 0, 600);
		}
	}

	void Sub_Menu()
	{
		Load();
		bool sell = false, send = false, accept = false, reject = false, stop = false;
		AddTitle("Sell My Car");

		if (state == NONE) AddOption("Put This Car On Sale", sell);
		else
		{
			static const char* text[] = { "", "Waiting for a buyer", "Buyer wants to meet you", "Go to the meeting point", "Buyer is coming", "Buyer is coming to your car", "Offer received" };
			AddBreak(std::string(text[state]) + " - asking $" + std::to_string(asking));
			if (state == ASKED) AddOption("Send Waypoint To Buyer", send);
			if (state == OFFER)
			{
				AddOption("Accept Offer: $" + std::to_string(offer), accept);
				AddOption("Reject Offer", reject);
			}
			AddOption("Cancel Sale", stop);
		}

		AddBreak("First Buyer Message");
		TimeRows("Message", randomFirst, firstMins, firstMin, firstMax);
		AddBreak("After Decline");
		Toggle("New Buyer After Decline", newAfterDecline);
		if (newAfterDecline) TimeRows("Next Buyer", randomNext, nextMins, nextMin, nextMax);
		AddBreak("Chances (%)");
		Number("Decline Chance", declinePct, 0, 100);
		Number("Lower Offer Chance", lowerPct, 0, 100);
		Number("Max Price Cut", maxCut, 0, 90);
		Number("Badly Damaged From", wreckFrom, 1, 100);
		Number("Decline If Badly Damaged", wreckDeclinePct, 0, 100);

		if (sell)
		{
			const Vehicle veh = GET_VEHICLE_PED_IS_IN(PLAYER_PED_ID(), true);
			if (!DOES_ENTITY_EXIST(veh)) { Msg("~r~Sit in your car first"); return; }
			const std::string s = Game::InputBox("", 9U, "Asking price:", "");
			if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos || std::atoi(s.c_str()) <= 0) return;
			asking = std::atoi(s.c_str());
			car = veh;
			SET_ENTITY_AS_MISSION_ENTITY(car, true, true);
			Schedule(randomFirst != 0, firstMins, firstMin, firstMax);
			Msg("Car is on sale. Wait for a message.");
		}
		if (send)
		{
			const Blip waypoint = GET_FIRST_BLIP_INFO_ID(8);
			if (!DOES_BLIP_EXIST(waypoint)) { Msg("~r~Set a waypoint on the map first"); return; }
			meet = GET_BLIP_INFO_ID_COORD(waypoint);
			// the map gives no height, use the road next to the point
			Vector3_t node;
			float heading = 0.0f;
			meet.z = GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(meet.x, meet.y, GET_ENTITY_COORDS(PLAYER_PED_ID(), 1).z, &node, &heading, 1, 3.0f, 0.0f) ? node.z : 0.0f;
			blip = ADD_BLIP_FOR_COORD(meet.x, meet.y, meet.z);
			SET_BLIP_ROUTE(blip, true);
			state = MEETING;
			Msg("Location sent. Take your car there.");
		}
		if (accept) Accept();
		if (reject) Declined("Okay, no deal then.");
		if (stop) Cancel("Sale cancelled");
	}
}
