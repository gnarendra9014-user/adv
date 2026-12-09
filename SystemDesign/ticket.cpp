class Ticket {
private:
  string ticketId;
  string vehicleNumber;
  int floorNumber;
  int slotNumber;
  time_t entryTime;

  bool getElapsedSeconds(time_t exitTime, double& elapsedSeconds) const {
    elapsedSeconds = difftime(exitTime, entryTime);
    if (elapsedSeconds < 0.0) {
      cout << "Exit time cannot be earlier than entry time.\n";
      return false;
    }
    return true;
  }

  void printTicketDetails() const {
    cout << "Ticket ID: " << ticketId << endl;
    cout << "Vehicle: " << vehicleNumber << endl;
    cout << "Floor: " << floorNumber << endl;
    cout << "Slot: " << slotNumber << endl;
    cout << "Entry Time: " << ctime(&entryTime);
  }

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

  string getParkingDuration(time_t exitTime = time(nullptr)) const {
    double elapsedSeconds = 0.0;
    if (!getElapsedSeconds(exitTime, elapsedSeconds)) {
      return "";
    }

    long long totalSeconds = static_cast<long long>(elapsedSeconds);
    long long hours = totalSeconds / 3600;
    long long minutes = (totalSeconds % 3600) / 60;
    long long seconds = totalSeconds % 60;

    return to_string(hours) + "h " + to_string(minutes) + "m " +
           to_string(seconds) + "s";
  }

  double calculateFee(double hourlyRate, time_t exitTime = time(nullptr)) const {
    if (hourlyRate < 0.0) {
      cout << "Hourly rate cannot be negative.\n";
      return 0.0;
    }

    double elapsedSeconds = 0.0;
    if (!getElapsedSeconds(exitTime, elapsedSeconds)) {
      return 0.0;
    }

    long long wholeHours = static_cast<long long>(elapsedSeconds / 3600.0);
    long long billedHours =
        (elapsedSeconds > static_cast<double>(wholeHours) * 3600.0)
            ? (wholeHours + 1)
            : wholeHours;
    if (billedHours < 1) {
      billedHours = 1;
    }

    return static_cast<double>(billedHours) * hourlyRate;
  }

  void displayTicket() {
    cout << "\n--- Parking Ticket ---\n";
    printTicketDetails();
  }

  bool printExitReceipt(double hourlyRate, time_t exitTime = time(nullptr)) const {
    if (hourlyRate < 0.0) {
      cout << "Hourly rate cannot be negative.\n";
      return false;
    }

    double elapsedSeconds = 0.0;
    if (!getElapsedSeconds(exitTime, elapsedSeconds)) {
      return false;
    }

    cout << "\n--- Parking Exit Receipt ---\n";
    printTicketDetails();
    cout << "Exit Time: " << ctime(&exitTime);
    cout << "Duration: " << getParkingDuration(exitTime) << endl;
    cout << "Total Fee: " << calculateFee(hourlyRate, exitTime) << endl;
    return true;
  }
};
