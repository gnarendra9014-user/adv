class Ticket {
private:
  string ticketId;
  string vehicleNumber;
  int floorNumber;
  int slotNumber;
  time_t entryTime;

public:
  Ticket(string id, string vehicle, int floor, int slot) {
    ticketId = id;
    vehicleNumber = vehicle;
    floorNumber = floor;
    slotNumber = slot;
    entryTime = time(nullptr);
  }

  string getTicketId() { return ticketId; }

  time_t getEntryTime() { return entryTime; }

  void displayTicket() {
    cout << "\n--- Parking Ticket ---\n";
    cout << "Ticket ID: " << ticketId << endl;
    cout << "Vehicle: " << vehicleNumber << endl;
    cout << "Floor: " << floorNumber << endl;
    cout << "Slot: " << slotNumber << endl;
    cout << "Entry Time: " << ctime(&entryTime);
  }
};