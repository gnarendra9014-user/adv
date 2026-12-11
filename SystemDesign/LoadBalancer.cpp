/*
 * Load Balancer with Consistent Hashing - Interview-Style Low-Level Design (LLD)
 *
 * Question:
 * Design and implement an L7/L4 Load Balancer that routes incoming client requests
 * across a pool of backend servers and supports:
 *   1. Dynamic server pool management: Register and deregister backend servers.
 *   2. Health checking: Mark servers healthy/unhealthy so failed nodes are bypassed.
 *   3. Pluggable routing algorithms via the Strategy Pattern:
 *      - RoundRobinStrategy: Distributes requests evenly in circular order.
 *      - LeastConnectionsStrategy: Routes to the healthy node with fewest active requests.
 *      - ConsistentHashStrategy: Hash ring with virtual nodes for sticky session routing
 *        and minimal key remapping when servers are added or removed.
 *   4. Connection lifecycle tracking (`routeRequest` / `releaseConnection`).
 *   5. Edge cases: Duplicate servers, missing servers, and all-servers-down fallback.
 */

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace std;

// -------------------------------------------------------------
// Deterministic Hash Utility (FNV-1a + Murmur3 32-bit avalanche mix)
// -------------------------------------------------------------
class HashUtil {
public:
    static uint32_t hash32(const string& input) {
        constexpr uint32_t FNV_OFFSET_BASIS = 2166136261u;
        constexpr uint32_t FNV_PRIME = 16777619u;

        uint32_t hash = FNV_OFFSET_BASIS;
        for (unsigned char ch : input) {
            hash ^= ch;
            hash *= FNV_PRIME;
        }

        // Avalanche finalizer ensures uniform distribution for sequential keys
        hash ^= hash >> 16;
        hash *= 0x85ebca6bu;
        hash ^= hash >> 13;
        hash *= 0xc2b2ae35u;
        hash ^= hash >> 16;
        return hash;
    }
};

// -------------------------------------------------------------
// Models: BackendServer & Request
// -------------------------------------------------------------
struct BackendServer {
    string id;
    string host;
    int port;
    bool healthy;
    int activeConnections;

    BackendServer(string serverId, string serverHost, int serverPort)
        : id(move(serverId)),
          host(move(serverHost)),
          port(serverPort),
          healthy(true),
          activeConnections(0) {}

    string address() const {
        return host + ":" + to_string(port);
    }
};

struct Request {
    string requestId;
    string clientKey; // e.g., userId, sessionId, or client IP

    Request(string id, string key) : requestId(move(id)), clientKey(move(key)) {}
};

// -------------------------------------------------------------
// Strategy Interface: LoadBalancingStrategy
// -------------------------------------------------------------
class LoadBalancingStrategy {
public:
    virtual ~LoadBalancingStrategy() = default;

    virtual string name() const = 0;

    virtual void onTopologyChanged(const vector<shared_ptr<BackendServer>>& /*healthyServers*/) {}

    virtual shared_ptr<BackendServer> selectServer(
        const vector<shared_ptr<BackendServer>>& healthyServers,
        const Request& request) = 0;
};

// -------------------------------------------------------------
// Strategy 1: Round Robin
// -------------------------------------------------------------
class RoundRobinStrategy : public LoadBalancingStrategy {
public:
    string name() const override { return "RoundRobin"; }

    void onTopologyChanged(const vector<shared_ptr<BackendServer>>& /*healthyServers*/) override {
        nextIndex_ = 0;
    }

    shared_ptr<BackendServer> selectServer(
        const vector<shared_ptr<BackendServer>>& healthyServers,
        const Request& /*request*/) override {
        if (healthyServers.empty()) {
            return nullptr;
        }
        auto chosen = healthyServers[nextIndex_ % healthyServers.size()];
        nextIndex_ = (nextIndex_ + 1) % healthyServers.size();
        return chosen;
    }

private:
    size_t nextIndex_ = 0;
};

// -------------------------------------------------------------
// Strategy 2: Least Connections
// -------------------------------------------------------------
class LeastConnectionsStrategy : public LoadBalancingStrategy {
public:
    string name() const override { return "LeastConnections"; }

    shared_ptr<BackendServer> selectServer(
        const vector<shared_ptr<BackendServer>>& healthyServers,
        const Request& /*request*/) override {
        if (healthyServers.empty()) {
            return nullptr;
        }

        auto best = healthyServers.front();
        for (const auto& server : healthyServers) {
            if (server->activeConnections < best->activeConnections ||
                (server->activeConnections == best->activeConnections && server->id < best->id)) {
                best = server;
            }
        }
        return best;
    }
};

// -------------------------------------------------------------
// Strategy 3: Consistent Hashing Ring with Virtual Nodes
// -------------------------------------------------------------
class ConsistentHashStrategy : public LoadBalancingStrategy {
public:
    explicit ConsistentHashStrategy(int virtualNodesPerServer = 100)
        : virtualNodes_(max(1, virtualNodesPerServer)) {}

    string name() const override {
        return "ConsistentHashing (vnodes=" + to_string(virtualNodes_) + ")";
    }

    void onTopologyChanged(const vector<shared_ptr<BackendServer>>& healthyServers) override {
        ring_.clear();
        for (const auto& server : healthyServers) {
            for (int v = 0; v < virtualNodes_; ++v) {
                uint32_t position = HashUtil::hash32(server->id + "#" + to_string(v));
                while (ring_.find(position) != ring_.end()) {
                    ++position; // Resolve rare 32-bit hash collision linearly
                }
                ring_[position] = server;
            }
        }
    }

    shared_ptr<BackendServer> selectServer(
        const vector<shared_ptr<BackendServer>>& healthyServers,
        const Request& request) override {
        if (healthyServers.empty() || ring_.empty()) {
            return nullptr;
        }

        uint32_t keyHash = HashUtil::hash32(request.clientKey);
        auto it = ring_.lower_bound(keyHash);
        if (it == ring_.end()) {
            it = ring_.begin(); // Wrap clockwise around the ring
        }
        return it->second;
    }

private:
    int virtualNodes_;
    map<uint32_t, shared_ptr<BackendServer>> ring_;
};

// -------------------------------------------------------------
// LoadBalancer Context
// -------------------------------------------------------------
class LoadBalancer {
public:
    explicit LoadBalancer(shared_ptr<LoadBalancingStrategy> strategy)
        : strategy_(move(strategy)) {}

    void setStrategy(shared_ptr<LoadBalancingStrategy> newStrategy) {
        if (!newStrategy) {
            cout << "[LoadBalancer] Strategy cannot be null.\n";
            return;
        }
        strategy_ = move(newStrategy);
        notifyTopologyChanged();
        cout << "[LoadBalancer] Switched strategy to: " << strategy_->name() << "\n";
    }

    bool addServer(const string& id, const string& host, int port) {
        if (id.empty() || port <= 0) {
            cout << "[LoadBalancer] Invalid server parameters for '" << id << "'.\n";
            return false;
        }
        if (findServer(id) != nullptr) {
            cout << "[LoadBalancer] Server '" << id << "' is already registered.\n";
            return false;
        }

        servers_.push_back(make_shared<BackendServer>(id, host, port));
        notifyTopologyChanged();
        cout << "[LoadBalancer] Added server " << id << " (" << host << ":" << port << ")\n";
        return true;
    }

    bool removeServer(const string& id) {
        for (auto it = servers_.begin(); it != servers_.end(); ++it) {
            if ((*it)->id == id) {
                cout << "[LoadBalancer] Removed server " << id << "\n";
                servers_.erase(it);
                notifyTopologyChanged();
                return true;
            }
        }
        cout << "[LoadBalancer] Cannot remove: server '" << id << "' not found.\n";
        return false;
    }

    bool setServerHealth(const string& id, bool isHealthy) {
        auto server = findServer(id);
        if (!server) {
            cout << "[LoadBalancer] Cannot update health: server '" << id << "' not found.\n";
            return false;
        }
        if (server->healthy == isHealthy) {
            return true;
        }

        server->healthy = isHealthy;
        notifyTopologyChanged();
        cout << "[HealthCheck] Server " << id << " marked "
             << (isHealthy ? "HEALTHY" : "UNHEALTHY") << "\n";
        return true;
    }

    shared_ptr<BackendServer> routeRequest(const Request& request) {
        if (!strategy_) {
            cout << "[LoadBalancer] No routing strategy configured.\n";
            return nullptr;
        }

        auto healthy = getHealthyServers();
        if (healthy.empty()) {
            cout << "[503 Service Unavailable] No healthy backend servers for request "
                 << request.requestId << "\n";
            return nullptr;
        }

        auto chosen = strategy_->selectServer(healthy, request);
        if (chosen) {
            chosen->activeConnections++;
        }
        return chosen;
    }

    void releaseConnection(const string& serverId) {
        auto server = findServer(serverId);
        if (server && server->activeConnections > 0) {
            server->activeConnections--;
        }
    }

    void printClusterStatus() const {
        cout << "\n--- Cluster Status ("
             << (strategy_ ? strategy_->name() : "None") << ") ---\n";
        for (const auto& server : servers_) {
            cout << "  [" << server->id << "] " << server->address()
                 << " | " << (server->healthy ? "HEALTHY  " : "UNHEALTHY")
                 << " | activeConns=" << server->activeConnections << "\n";
        }
        cout << "----------------------------------------------\n";
    }

private:
    shared_ptr<BackendServer> findServer(const string& id) const {
        for (const auto& server : servers_) {
            if (server->id == id) {
                return server;
            }
        }
        return nullptr;
    }

    vector<shared_ptr<BackendServer>> getHealthyServers() const {
        vector<shared_ptr<BackendServer>> healthy;
        for (const auto& server : servers_) {
            if (server->healthy) {
                healthy.push_back(server);
            }
        }
        return healthy;
    }

    void notifyTopologyChanged() {
        if (strategy_) {
            strategy_->onTopologyChanged(getHealthyServers());
        }
    }

    vector<shared_ptr<BackendServer>> servers_;
    shared_ptr<LoadBalancingStrategy> strategy_;
};

// -------------------------------------------------------------
// Driver Demo
// -------------------------------------------------------------
int main() {
    cout << "====================================================\n";
    cout << "   Load Balancer & Consistent Hashing - LLD Demo    \n";
    cout << "====================================================\n\n";

    LoadBalancer lb(make_shared<RoundRobinStrategy>());

    lb.addServer("app-1", "10.0.1.11", 8080);
    lb.addServer("app-2", "10.0.1.12", 8080);
    lb.addServer("app-3", "10.0.1.13", 8080);
    lb.addServer("app-1", "10.0.1.99", 8080); // Duplicate check

    // 1. Round Robin Routing
    cout << "\n--- Test 1: Round Robin Routing ---\n";
    for (int i = 1; i <= 4; ++i) {
        Request req("req-" + to_string(i), "client-" + to_string(i));
        auto srv = lb.routeRequest(req);
        cout << req.requestId << " -> " << (srv ? srv->id : "NONE") << "\n";
        if (srv) {
            lb.releaseConnection(srv->id);
        }
    }

    // 2. Least Connections Routing
    cout << "\n--- Test 2: Least Connections Routing ---\n";
    lb.setStrategy(make_shared<LeastConnectionsStrategy>());
    auto s1 = lb.routeRequest(Request("req-a", "u1")); // -> app-1 (1 conn)
    auto s2 = lb.routeRequest(Request("req-b", "u2")); // -> app-2 (1 conn)
    auto s3 = lb.routeRequest(Request("req-c", "u3")); // -> app-3 (1 conn)
    auto s4 = lb.routeRequest(Request("req-d", "u4")); // -> app-1 (2 conns)
    lb.printClusterStatus();

    // Release app-2 connection so app-2 becomes least loaded (0 conns)
    if (s2) lb.releaseConnection(s2->id);
    auto s5 = lb.routeRequest(Request("req-e", "u5")); // Should pick app-2
    cout << "After releasing " << (s2 ? s2->id : "?") << ", req-e -> "
         << (s5 ? s5->id : "NONE") << "\n";

    for (const auto& held : {s1, s3, s4, s5}) {
        if (held) lb.releaseConnection(held->id);
    }

    // 3. Consistent Hashing & Minimal Key Remapping on Node Failure
    cout << "\n--- Test 3: Consistent Hashing & Failover ---\n";
    lb.setStrategy(make_shared<ConsistentHashStrategy>(100));

    vector<string> keys = {
        "user:101", "user:102", "user:103", "user:104",
        "user:105", "user:106", "user:107", "user:108"
    };

    unordered_map<string, string> initialMapping;
    for (const string& key : keys) {
        auto srv = lb.routeRequest(Request("init-" + key, key));
        initialMapping[key] = srv->id;
        lb.releaseConnection(srv->id);
        cout << "  " << key << " -> " << initialMapping[key] << "\n";
    }

    // Verify sticky routing on repeat lookup
    auto repeat = lb.routeRequest(Request("repeat", "user:103"));
    lb.releaseConnection(repeat->id);
    cout << "Sticky check for user:103: "
         << (repeat->id == initialMapping["user:103"] ? "PASS" : "FAIL") << "\n";

    // Mark app-2 unhealthy and verify minimal remapping
    cout << "\nMarking app-2 UNHEALTHY...\n";
    lb.setServerHealth("app-2", false);

    int preservedOnHealthyNodes = 0;
    int eligiblePreserved = 0;
    for (const string& key : keys) {
        auto srv = lb.routeRequest(Request("failover-" + key, key));
        lb.releaseConnection(srv->id);
        cout << "  " << key << ": " << initialMapping[key] << " -> " << srv->id << "\n";
        if (initialMapping[key] != "app-2") {
            eligiblePreserved++;
            if (srv->id == initialMapping[key]) {
                preservedOnHealthyNodes++;
            }
        }
    }
    cout << "Keys on surviving nodes preserved without remapping: "
         << preservedOnHealthyNodes << "/" << eligiblePreserved << "\n";

    // 4. All servers unhealthy edge case
    cout << "\n--- Test 4: All Servers Down & Recovery ---\n";
    lb.setServerHealth("app-1", false);
    lb.setServerHealth("app-3", false);
    lb.routeRequest(Request("req-down", "user:999")); // Should return 503 / nullptr

    lb.setServerHealth("app-2", true);
    auto recovered = lb.routeRequest(Request("req-recover", "user:999"));
    cout << "After app-2 recovers, req-recover -> "
         << (recovered ? recovered->id : "NONE") << "\n";
    if (recovered) lb.releaseConnection(recovered->id);

    lb.removeServer("app-3");
    lb.removeServer("unknown-node");
    lb.printClusterStatus();

    return 0;
}
