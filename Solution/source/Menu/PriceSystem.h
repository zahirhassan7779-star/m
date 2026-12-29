// Price system: Shift+P on any option sets its price, optional "service station only" lock for vehicle options
#pragma once
#include <string>

namespace PriceSystem
{
	bool IsLocked(int sub);                              // vehicle menu, lock ON and not at a station
	bool Allow(int sub, const std::string& label);       // lock check + payment, call when an option is pressed
	void Highlighted(int sub, const std::string& label); // Shift+P on the highlighted option
	int PriceOf(int sub, const std::string& label);
	bool AtStation();                                    // near a marked service station
	bool Pay(int cost, int preferred = 0, int* payer = nullptr);                                  // take money from the story character
	void Receive(long long amount);                      // add sale money to the story character
	bool CanReceive();
	void Sub_Menu();
}
