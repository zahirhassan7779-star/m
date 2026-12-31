// Car password lock: every car (model + number plate) can have its own password
#pragma once
#include <string>

namespace CarLock
{
	void Tick();                                      // keeps locked cars shut, asks the password on Enter
	bool Blocks(int sub, const std::string& label);   // vehicle menu option not allowed on a locked car
	bool IsLockedCar(int veh);
	void MenuOptions(int veh);                        // the password rows in Vehicle Options
}
