// New car delivery to a waypoint, and repair / wash with mechanics at a service station
#pragma once
#include <string>

namespace DeliveryService
{
	void Sub_Menu();
	void Sub_Showroom();                                    // colour and changes for the next order
	void Sub_Colours();                                    // metallic colour list for the showroom
	void Sub_AllCars();                                    // full category list, add-on cars included
	void Forget(const std::string& plate, unsigned long model); // remove a sold car
	void AddCarOption(const std::string& text, unsigned long model);
	void AskIdentity(int veh);                             // plate / registration name for a spawned car
	void SpawnSettingRow();                                // on / off row for the question above
	void Tick(); // call every frame
	bool ChangePlate(int veh, const std::string& plate); // charges the plate price, false = do not change
}
