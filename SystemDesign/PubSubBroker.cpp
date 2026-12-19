/*
 * Pub-Sub Message Broker (Kafka-style Event Bus) - Interview-Style Low-Level Design (LLD)
 *
 * Question:
 * Design and implement an in-memory, thread-safe Pub-Sub Message Broker that supports:
 *   1. Topics divided into multiple append-only Partitions with monotonic offsets.
 *   2. Partition routing on publish:
 *      - Keyed messages hash deterministically to the same partition (per-key ordering).
 *      - Unkeyed messages distribute round-robin across partitions.
 *   3. Consumer Groups:
 *      - Independent groups each receive the full stream of messages (pub-sub fan-out).
 *      - Consumers within the same group share partitions via automatic rebalancing.
 *   4. Per-group offset management:
 *      - `poll` advances the read cursor (`nextOffset`) without committing.
 *      - `commitOffset` persists the consumer group's processed offset.
 *      - `seekOffset` repositions the read cursor for message replay.
 *   5. Edge cases: Duplicate/missing topics, empty consumer groups, unsubscribed polls,
 *      invalid partition IDs, and out-of-bounds offsets.
 */

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace std;
using namespace std::chrono;

// -------------------------------------------------------------
// Deterministic Hash Helper (FNV-1a + Murmur3 32-bit finalizer)
// -------------------------------------------------------------
uint32_t hashPartitionKey(const string& key) {
    constexpr uint32_t FNV_OFFSET_BASIS = 2166136261u;
    constexpr uint32_t FNV_PRIME = 16777619u;

    uint32_t hash = FNV_OFFSET_BASIS;
    for (unsigned char ch : key) {
        hash ^= ch;
        hash *= FNV_PRIME;
    }
    hash ^= hash >> 16;
    hash *= 0x85ebca6bu;
    hash ^= hash >> 13;
    hash *= 0xc2b2ae35u;
    hash ^= hash >> 16;
    return hash;
}

// -------------------------------------------------------------
// Message, Partition & Topic Models
// -------------------------------------------------------------
struct Message {
    long long offset;
    int partitionId;
    string key;
    string payload;
    long long timestampMs;

    Message(long long off, int partId, string k, string body, long long ts)
        : offset(off),
          partitionId(partId),
          key(move(k)),
          payload(move(body)),
          timestampMs(ts) {}
};

class Partition {
public:
    explicit Partition(int id) : id_(id) {}

    int id() const { return id_; }

    size_t size() const { return log_.size(); }

    long long append(const string& key, const string& payload) {
        long long offset = static_cast<long long>(log_.size());
        long long nowMs = duration_cast<milliseconds>(
                              system_clock::now().time_since_epoch())
                              .count();
        log_.emplace_back(offset, id_, key, payload, nowMs);
        return offset;
    }

    vector<Message> readFrom(long long startOffset, size_t maxMessages) const {
        vector<Message> batch;
        if (startOffset < 0 || maxMessages == 0) {
            return batch;
        }
        size_t idx = static_cast<size_t>(startOffset);
        while (idx < log_.size() && batch.size() < maxMessages) {
            batch.push_back(log_[idx]);
            ++idx;
        }
        return batch;
    }

private:
    int id_;
    vector<Message> log_;
};

struct ConsumerGroup {
    string groupId;
    vector<string> members;
    map<string, vector<int>> assignments; // consumerId -> assigned partition IDs
    map<int, long long> nextOffset;       // partitionId -> next unread offset
    map<int, long long> committedOffset;  // partitionId -> last committed offset (-1 if none)

    explicit ConsumerGroup(string id) : groupId(move(id)) {}

    void rebalance(size_t numPartitions) {
        assignments.clear();
        for (const string& member : members) {
            assignments[member] = {};
        }
        if (members.empty()) {
            return;
        }
        for (size_t p = 0; p < numPartitions; ++p) {
            const string& owner = members[p % members.size()];
            assignments[owner].push_back(static_cast<int>(p));
        }
    }
};

struct Topic {
    string name;
    vector<Partition> partitions;
    size_t roundRobinCursor = 0;
    map<string, ConsumerGroup> groups;

    Topic(string topicName, size_t numPartitions) : name(move(topicName)) {
        partitions.reserve(numPartitions);
        for (size_t i = 0; i < numPartitions; ++i) {
            partitions.emplace_back(static_cast<int>(i));
        }
    }

    int choosePartition(const string& key) {
        if (!key.empty()) {
            return static_cast<int>(hashPartitionKey(key) % partitions.size());
        }
        int chosen = static_cast<int>(roundRobinCursor % partitions.size());
        roundRobinCursor = (roundRobinCursor + 1) % partitions.size();
        return chosen;
    }

    bool isValidPartition(int partitionId) const {
        return partitionId >= 0 &&
               static_cast<size_t>(partitionId) < partitions.size();
    }
};

// -------------------------------------------------------------
// Thread-Safe Message Broker
// -------------------------------------------------------------
class MessageBroker {
public:
    bool createTopic(const string& name, size_t numPartitions = 1) {
        if (name.empty() || numPartitions == 0) {
            cout << "[createTopic] Invalid topic name or partition count.\n";
            return false;
        }

        lock_guard<mutex> lock(mutex_);
        if (topics_.find(name) != topics_.end()) {
            cout << "[createTopic] Topic '" << name << "' already exists.\n";
            return false;
        }

        topics_.emplace(name, Topic(name, numPartitions));
        cout << "[createTopic] Created topic '" << name << "' with "
             << numPartitions << " partition(s).\n";
        return true;
    }

    optional<pair<int, long long>> publish(const string& topicName,
                                           const string& key,
                                           const string& payload) {
        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        if (!topic) {
            cout << "[publish] Topic not found: '" << topicName << "'.\n";
            return nullopt;
        }

        int partitionId = topic->choosePartition(key);
        long long offset = topic->partitions[static_cast<size_t>(partitionId)]
                               .append(key, payload);
        return make_pair(partitionId, offset);
    }

    bool subscribe(const string& topicName,
                   const string& groupId,
                   const string& consumerId,
                   bool fromEarliest = true) {
        if (groupId.empty() || consumerId.empty()) {
            cout << "[subscribe] Group ID and consumer ID must be non-empty.\n";
            return false;
        }

        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        if (!topic) {
            cout << "[subscribe] Topic not found: '" << topicName << "'.\n";
            return false;
        }

        auto [groupIt, inserted] =
            topic->groups.emplace(groupId, ConsumerGroup(groupId));
        ConsumerGroup& group = groupIt->second;

        if (inserted) {
            for (const Partition& partition : topic->partitions) {
                group.nextOffset[partition.id()] =
                    fromEarliest ? 0 : static_cast<long long>(partition.size());
                group.committedOffset[partition.id()] = -1;
            }
        }

        if (find(group.members.begin(), group.members.end(), consumerId) ==
            group.members.end()) {
            group.members.push_back(consumerId);
            group.rebalance(topic->partitions.size());
        }
        return true;
    }

    bool unsubscribe(const string& topicName,
                     const string& groupId,
                     const string& consumerId) {
        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        ConsumerGroup* group = findGroupLocked(topic, groupId);
        if (!group) {
            cout << "[unsubscribe] Group '" << groupId << "' not found on topic '"
                 << topicName << "'.\n";
            return false;
        }

        auto it = find(group->members.begin(), group->members.end(), consumerId);
        if (it == group->members.end()) {
            cout << "[unsubscribe] Consumer '" << consumerId
                 << "' is not a member of group '" << groupId << "'.\n";
            return false;
        }

        group->members.erase(it);
        group->rebalance(topic->partitions.size());
        return true;
    }

    vector<Message> poll(const string& topicName,
                         const string& groupId,
                         const string& consumerId,
                         size_t maxMessages = 10) {
        vector<Message> results;
        if (maxMessages == 0) {
            return results;
        }

        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        ConsumerGroup* group = findGroupLocked(topic, groupId);
        if (!group) {
            cout << "[poll] Group '" << groupId << "' not found on topic '"
                 << topicName << "'.\n";
            return results;
        }

        auto assignIt = group->assignments.find(consumerId);
        if (assignIt == group->assignments.end()) {
            cout << "[poll] Consumer '" << consumerId
                 << "' is not subscribed to group '" << groupId << "'.\n";
            return results;
        }

        for (int partitionId : assignIt->second) {
            if (results.size() >= maxMessages) {
                break;
            }
            size_t remaining = maxMessages - results.size();
            const Partition& partition =
                topic->partitions[static_cast<size_t>(partitionId)];
            long long start = group->nextOffset[partitionId];
            vector<Message> batch = partition.readFrom(start, remaining);
            if (!batch.empty()) {
                group->nextOffset[partitionId] = batch.back().offset + 1;
                results.insert(results.end(), batch.begin(), batch.end());
            }
        }
        return results;
    }

    bool commitOffset(const string& topicName,
                      const string& groupId,
                      int partitionId,
                      long long offset) {
        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        ConsumerGroup* group = findGroupLocked(topic, groupId);
        if (!group || !topic->isValidPartition(partitionId)) {
            cout << "[commitOffset] Invalid topic, group, or partition.\n";
            return false;
        }

        long long partitionSize =
            static_cast<long long>(topic->partitions[static_cast<size_t>(partitionId)].size());
        if (offset < 0 || offset >= partitionSize) {
            cout << "[commitOffset] Offset " << offset
                 << " out of range for partition " << partitionId << ".\n";
            return false;
        }

        group->committedOffset[partitionId] = offset;
        return true;
    }

    bool seekOffset(const string& topicName,
                    const string& groupId,
                    int partitionId,
                    long long newOffset) {
        lock_guard<mutex> lock(mutex_);
        Topic* topic = findTopicLocked(topicName);
        ConsumerGroup* group = findGroupLocked(topic, groupId);
        if (!group || !topic->isValidPartition(partitionId)) {
            cout << "[seekOffset] Invalid topic, group, or partition.\n";
            return false;
        }

        long long partitionSize =
            static_cast<long long>(topic->partitions[static_cast<size_t>(partitionId)].size());
        if (newOffset < 0 || newOffset > partitionSize) {
            cout << "[seekOffset] Offset " << newOffset
                 << " out of range for partition " << partitionId << ".\n";
            return false;
        }

        group->nextOffset[partitionId] = newOffset;
        return true;
    }

    long long getCommittedOffset(const string& topicName,
                                 const string& groupId,
                                 int partitionId) const {
        lock_guard<mutex> lock(mutex_);
        const Topic* topic = findTopicLocked(topicName);
        const ConsumerGroup* group = findGroupLocked(topic, groupId);
        if (!group || !topic->isValidPartition(partitionId)) {
            return -1;
        }
        auto it = group->committedOffset.find(partitionId);
        return (it != group->committedOffset.end()) ? it->second : -1;
    }

    void printTopicStatus(const string& topicName) const {
        lock_guard<mutex> lock(mutex_);
        const Topic* topic = findTopicLocked(topicName);
        if (!topic) {
            cout << "[printTopicStatus] Topic not found: '" << topicName << "'.\n";
            return;
        }

        cout << "\n--- Topic Status: '" << topic->name << "' ("
             << topic->partitions.size() << " partitions) ---\n";
        for (const Partition& partition : topic->partitions) {
            cout << "  Partition " << partition.id() << ": "
                 << partition.size() << " message(s)\n";
        }
        for (const auto& [groupId, group] : topic->groups) {
            cout << "  Group '" << groupId << "':\n";
            for (const auto& [consumerId, parts] : group.assignments) {
                cout << "    " << consumerId << " -> [";
                for (size_t i = 0; i < parts.size(); ++i) {
                    cout << parts[i] << (i + 1 < parts.size() ? ", " : "");
                }
                cout << "]\n";
            }
            for (const auto& [partId, committed] : group.committedOffset) {
                long long next = group.nextOffset.at(partId);
                cout << "    p" << partId << ": next=" << next
                     << ", committed=" << committed << "\n";
            }
        }
        cout << "----------------------------------------------\n";
    }

private:
    Topic* findTopicLocked(const string& topicName) {
        auto it = topics_.find(topicName);
        return (it != topics_.end()) ? &it->second : nullptr;
    }

    const Topic* findTopicLocked(const string& topicName) const {
        auto it = topics_.find(topicName);
        return (it != topics_.end()) ? &it->second : nullptr;
    }

    static ConsumerGroup* findGroupLocked(Topic* topic, const string& groupId) {
        if (!topic) {
            return nullptr;
        }
        auto it = topic->groups.find(groupId);
        return (it != topic->groups.end()) ? &it->second : nullptr;
    }

    static const ConsumerGroup* findGroupLocked(const Topic* topic,
                                                const string& groupId) {
        if (!topic) {
            return nullptr;
        }
        auto it = topic->groups.find(groupId);
        return (it != topic->groups.end()) ? &it->second : nullptr;
    }

    mutable mutex mutex_;
    unordered_map<string, Topic> topics_;
};

// -------------------------------------------------------------
// Helper to print polled messages
// -------------------------------------------------------------
void printBatch(const string& label, const vector<Message>& messages) {
    cout << label << " (" << messages.size() << " msg):\n";
    for (const Message& msg : messages) {
        cout << "  [p" << msg.partitionId << " @" << msg.offset << "] "
             << "key=\"" << msg.key << "\" payload=\"" << msg.payload << "\"\n";
    }
}

// -------------------------------------------------------------
// Driver Demo
// -------------------------------------------------------------
int main() {
    cout << "====================================================\n";
    cout << "    Pub-Sub Message Broker (Kafka-style) - LLD      \n";
    cout << "====================================================\n\n";

    MessageBroker broker;

    // 1. Topic creation & keyed / round-robin publishing
    cout << "--- Test 1: Topic Creation & Partition Routing ---\n";
    broker.createTopic("orders", 3);
    broker.createTopic("orders", 3);  // Duplicate rejected
    broker.createTopic("invalid", 0); // Zero partitions rejected

    auto r1 = broker.publish("orders", "user-42", "order-placed:1001");
    auto r2 = broker.publish("orders", "user-42", "order-paid:1001");
    auto r3 = broker.publish("orders", "user-7", "order-placed:1002");
    auto r4 = broker.publish("orders", "", "audit:unkeyed-1");
    auto r5 = broker.publish("orders", "", "audit:unkeyed-2");
    auto r6 = broker.publish("orders", "", "audit:unkeyed-3");

    cout << "Sticky key check for 'user-42' (p" << r1->first << " == p"
         << r2->first << "): " << (r1->first == r2->first ? "PASS" : "FAIL")
         << "\n";
    cout << "Published unkeyed messages to partitions: p" << r4->first << ", p"
         << r5->first << ", p" << r6->first << " (and user-7 -> p" << r3->first
         << ")\n";

    // 2. Consumer group fan-out & rebalancing within a group
    cout << "\n--- Test 2: Consumer Groups & Partition Balancing ---\n";
    broker.subscribe("orders", "billing", "billing-1");
    broker.subscribe("orders", "analytics", "worker-1");
    broker.subscribe("orders", "analytics", "worker-2");

    auto billingMsgs = broker.poll("orders", "billing", "billing-1", 20);
    printBatch("billing-1 polled", billingMsgs);

    auto w1Msgs = broker.poll("orders", "analytics", "worker-1", 20);
    auto w2Msgs = broker.poll("orders", "analytics", "worker-2", 20);
    printBatch("analytics/worker-1 polled", w1Msgs);
    printBatch("analytics/worker-2 polled", w2Msgs);
    cout << "Total analytics messages across workers: "
         << (w1Msgs.size() + w2Msgs.size()) << " (expected 6)\n";

    // 3. Offset commit & replay via seekOffset
    cout << "\n--- Test 3: Offset Commit & Replay ---\n";
    int user42Part = r1->first;
    broker.commitOffset("orders", "billing", user42Part, 0);
    cout << "Committed offset on billing/p" << user42Part << ": "
         << broker.getCommittedOffset("orders", "billing", user42Part) << "\n";

    broker.seekOffset("orders", "billing", user42Part, 0);
    auto replayed = broker.poll("orders", "billing", "billing-1", 2);
    printBatch("billing-1 replayed from p" + to_string(user42Part) + " @0",
               replayed);

    // 4. Rebalance on unsubscribe & edge cases
    cout << "\n--- Test 4: Unsubscribe Rebalance & Edge Cases ---\n";
    broker.unsubscribe("orders", "analytics", "worker-2");
    broker.publish("orders", "user-99", "order-shipped:1003");
    auto w1AfterRebalance = broker.poll("orders", "analytics", "worker-1", 10);
    printBatch("analytics/worker-1 after worker-2 left", w1AfterRebalance);

    broker.poll("missing-topic", "billing", "billing-1");
    broker.poll("orders", "analytics", "worker-2"); // No longer subscribed
    broker.commitOffset("orders", "billing", 9, 0);  // Invalid partition
    broker.commitOffset("orders", "billing", 0, 99); // Out-of-range offset
    broker.seekOffset("orders", "billing", 0, -1);   // Negative offset

    broker.printTopicStatus("orders");
    return 0;
}
