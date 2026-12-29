// Bank accounts: balance, vehicles, lands/houses, selling, transfers and who pays
#pragma once
#include <string>

namespace AccountSystem
{
	bool Enabled();
	int Pay(long long cost, int preferred);                 // returns the paying account id, 0 = not paid
	int CurrentId();                                        // account of the character you are playing
	int FindByName(const std::string& name);                // 0 = no such account
	int OwnerOf(const std::string& plate, unsigned model);  // 0 = not registered
	int OwnerOfVehicle(int veh);
	void Register(int owner, const std::string& plate, unsigned model, long long price);
	std::string SellToNpc(const std::string& plate, unsigned model, long long amount); // returns the paid account name
	void Replate(const std::string& oldPlate, unsigned model, const std::string& newPlate);
	void RegistrationOption(int veh);                       // "Car Registration Name" row in a vehicle menu
	void Sub_List();
	void Sub_View();
	void Sub_Vehicle();
	void Sub_Land();
	void Sub_NewLand();
	void Sub_Pick();
	void OpenTransfer();                                    // choose sender, then receiver
	bool PickingPed();                                      // "Select Ped For This Account" is open
	bool TakePed(unsigned model);                           // true = the ped was taken for the account, do not spawn it
	void Tick();
}
