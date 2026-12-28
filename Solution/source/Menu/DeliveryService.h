// New car delivery to a waypoint, and repair / wash with mechanics at a service station
#pragma once
#include <string>

namespace DeliveryService
{
	void Sub_Menu();
	void Sub_Pets();
	void Tick(); // call every frame
	bool ChangePlate(int veh, const std::string& plate); // charges the plate price, false = do not change
}
