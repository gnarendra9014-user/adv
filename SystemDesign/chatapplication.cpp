
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

using namespace std;

// Message class
class Message {
public:
  int messageId;
  string sender;
  string receiver;
  string content;
  string timestamp;

  Message(int id, string s, string r, string c) {
    messageId = id;
    sender = s;
    receiver = r;
    content = c;
    timestamp = "2026-12-04";
  }

  void displayMessage() {
    cout << "[" << timestamp << "] " << sender << ": " << content << endl;
  }
};

// User class
class User {
public:
  int userId;
  string username;
  string phoneNumber;
  bool isOnline;

  User(int id, string name, string phone) {
    userId = id;
    username = name;
    phoneNumber = phone;
    isOnline = false;
  }

  void goOnline() {
    isOnline = true;
    cout << username << " is online.\n";
  }

  void goOffline() {
    isOnline = false;
    cout << username << " is offline.\n";
  }
};

// Chat class
class Chat {
public:
  int chatId;
  User *user1;
  User *user2;
  vector<Message> messages;

  Chat(int id, User *u1, User *u2) {
    chatId = id;
    user1 = u1;
    user2 = u2;
  }

  void sendMessage(User *sender, string content) {
    User *receiver = (sender == user1) ? user2 : user1;

    static int messageCounter = 1;

    Message msg(messageCounter++, sender->username, receiver->username,
                content);

    messages.push_back(msg);

    cout << "\nMessage sent successfully!\n";
  }

  void showChatHistory() {
    cout << "\n--- Chat History ---\n";

    for (auto &msg : messages) {
      msg.displayMessage();
    }
  }
};

// Chat Application class
class ChatApplication {
private:
  vector<User> users;
  vector<Chat> chats;

public:
  void registerUser(int id, string name, string phone) {
    users.emplace_back(id, name, phone);
    cout << "User registered: " << name << endl;
  }

  User *findUser(int id) {
    for (auto &user : users) {
      if (user.userId == id)
        return &user;
    }
    return nullptr;
  }

  void createChat(int chatId, int userId1, int userId2) {
    User *u1 = findUser(userId1);
    User *u2 = findUser(userId2);

    if (u1 == nullptr || u2 == nullptr) {
      cout << "User not found!\n";
      return;
    }

    chats.emplace_back(chatId, u1, u2);
    cout << "Chat created successfully!\n";
  }

  Chat *findChat(int chatId) {
    for (auto &chat : chats) {
      if (chat.chatId == chatId)
        return &chat;
    }
    return nullptr;
  }

  void sendMessage(int chatId, int senderId, string content) {
    Chat *chat = findChat(chatId);
    User *sender = findUser(senderId);

    if (chat == nullptr || sender == nullptr) {
      cout << "Invalid chat or user!\n";
      return;
    }

    if (sender != chat->user1 && sender != chat->user2) {
      cout << "User is not part of this chat!\n";
      return;
    }

    chat->sendMessage(sender, content);
  }

  void showHistory(int chatId) {
    Chat *chat = findChat(chatId);

    if (chat == nullptr) {
      cout << "Chat not found!\n";
      return;
    }

    chat->showChatHistory();
  }
};

// Main function
int main() {
  ChatApplication app;

  // Register users
  app.registerUser(1, "Nani", "9876543210");
  app.registerUser(2, "Rahul", "9876543211");

  // Create chat
  app.createChat(101, 1, 2);

  // Send messages
  app.sendMessage(101, 1, "Hey Rahul!");
  app.sendMessage(101, 2, "Hey Nani! How are you?");
  app.sendMessage(101, 1, "I am good!");

  // Display chat history
  app.showHistory(101);

  return 0;
}
