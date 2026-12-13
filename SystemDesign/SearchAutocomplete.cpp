/*
 * Search Autocomplete / Typeahead System - Interview-Style Low-Level Design (LLD)
 *
 * Question:
 * Design and implement a Search Autocomplete System (similar to Google Search
 * Typeahead / LeetCode 642) that supports:
 *   1. Prefix indexing with a Trie (`TrieNode`) storing query frequencies.
 *   2. Top-K suggestion retrieval (`suggest(prefix, k)`) ranked by descending
 *      frequency and lexicographical order for ties using a bounded Min-Heap.
 *   3. Query normalization: Case-insensitive matching with whitespace trimming
 *      and collapsing.
 *   4. Interactive live-typing session (`inputChar(ch, k)`):
 *      - Returns top-K suggestions after each character typed.
 *      - Commits and indexes the completed phrase when '#' is entered.
 *   5. Dynamic updates and deletion (`recordQuery`, `removeQuery` with branch pruning).
 */

#include <algorithm>
#include <cctype>
#include <iostream>
#include <memory>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

using namespace std;

// -------------------------------------------------------------
// Suggestion Model & Ranking Comparator
// -------------------------------------------------------------
struct Suggestion {
    string phrase;
    int frequency;

    Suggestion(string p, int freq) : phrase(move(p)), frequency(freq) {}
};

// Returns true if `a` should rank higher than `b` in autocomplete output.
bool isHigherRanked(const Suggestion& a, const Suggestion& b) {
    if (a.frequency != b.frequency) {
        return a.frequency > b.frequency;
    }
    return a.phrase < b.phrase;
}

// Min-heap comparator: places the lowest-ranked candidate at top() for O(M log K) pruning.
struct MinHeapComparator {
    bool operator()(const Suggestion& a, const Suggestion& b) const {
        return isHigherRanked(a, b);
    }
};

// -------------------------------------------------------------
// Trie Node
// -------------------------------------------------------------
struct TrieNode {
    unordered_map<char, unique_ptr<TrieNode>> children;
    bool isEnd = false;
    int frequency = 0;
    int terminalCount = 0; // Total complete phrases in this subtree (for pruning)
};

// -------------------------------------------------------------
// Autocomplete Engine
// -------------------------------------------------------------
class AutocompleteEngine {
public:
    AutocompleteEngine() : root_(make_unique<TrieNode>()) {}

    // Inserts a query phrase or increments its frequency by `weight`.
    bool recordQuery(const string& rawPhrase, int weight = 1) {
        if (weight <= 0) {
            cout << "[recordQuery] Weight must be positive.\n";
            return false;
        }

        string phrase = normalizeText(rawPhrase, /*trimTrailing=*/true);
        if (phrase.empty()) {
            cout << "[recordQuery] Cannot record empty query.\n";
            return false;
        }

        TrieNode* existing = findNode(phrase);
        bool isNewPhrase = (existing == nullptr || !existing->isEnd);

        TrieNode* curr = root_.get();
        if (isNewPhrase) {
            curr->terminalCount++;
        }

        for (char ch : phrase) {
            auto& child = curr->children[ch];
            if (!child) {
                child = make_unique<TrieNode>();
            }
            curr = child.get();
            if (isNewPhrase) {
                curr->terminalCount++;
            }
        }

        curr->isEnd = true;
        curr->frequency += weight;
        if (isNewPhrase) {
            totalQueries_++;
        }
        return true;
    }

    // Removes an indexed phrase and prunes unused Trie branches.
    bool removeQuery(const string& rawPhrase) {
        string phrase = normalizeText(rawPhrase, /*trimTrailing=*/true);
        if (phrase.empty()) {
            return false;
        }

        TrieNode* target = findNode(phrase);
        if (!target || !target->isEnd) {
            cout << "[removeQuery] Phrase not found: '" << rawPhrase << "'.\n";
            return false;
        }

        target->isEnd = false;
        target->frequency = 0;
        totalQueries_--;

        TrieNode* curr = root_.get();
        curr->terminalCount--;
        for (char ch : phrase) {
            auto it = curr->children.find(ch);
            if (it == curr->children.end()) {
                break;
            }
            it->second->terminalCount--;
            if (it->second->terminalCount <= 0) {
                curr->children.erase(it);
                break;
            }
            curr = it->second.get();
        }
        return true;
    }

    // Returns top-K suggestions matching `rawPrefix`.
    vector<Suggestion> suggest(const string& rawPrefix, size_t k = 5) const {
        if (k == 0) {
            return {};
        }

        // Preserve a single trailing space if user typed e.g. "system " to narrow to multi-word matches
        string prefix = normalizeText(rawPrefix, /*trimTrailing=*/false);
        if (prefix.empty()) {
            return {};
        }

        TrieNode* prefixNode = findNode(prefix);
        if (!prefixNode) {
            return {};
        }

        priority_queue<Suggestion, vector<Suggestion>, MinHeapComparator> minHeap;
        string buffer = prefix;
        collectTopK(prefixNode, buffer, k, minHeap);

        vector<Suggestion> results;
        results.reserve(minHeap.size());
        while (!minHeap.empty()) {
            results.push_back(minHeap.top());
            minHeap.pop();
        }
        reverse(results.begin(), results.end());
        return results;
    }

    // Simulates interactive keystroke-by-keystroke input ('#' submits the phrase).
    vector<Suggestion> inputChar(char ch, size_t k = 3) {
        if (ch == '#') {
            if (!activeBuffer_.empty()) {
                recordQuery(activeBuffer_, 1);
                activeBuffer_.clear();
            }
            return {};
        }

        activeBuffer_.push_back(ch);
        return suggest(activeBuffer_, k);
    }

    void resetSession() { activeBuffer_.clear(); }

    string getActiveBuffer() const { return activeBuffer_; }

    size_t getTotalQueries() const { return totalQueries_; }

private:
    static string normalizeText(const string& raw, bool trimTrailing) {
        string normalized;
        normalized.reserve(raw.size());

        bool seenNonSpace = false;
        bool pendingSpace = false;

        for (unsigned char uch : raw) {
            if (isspace(uch)) {
                if (seenNonSpace) {
                    pendingSpace = true;
                }
                continue;
            }

            if (pendingSpace) {
                normalized.push_back(' ');
                pendingSpace = false;
            }
            normalized.push_back(static_cast<char>(tolower(uch)));
            seenNonSpace = true;
        }

        if (!trimTrailing && pendingSpace && !normalized.empty()) {
            normalized.push_back(' ');
        }
        return normalized;
    }

    TrieNode* findNode(const string& normalizedPrefix) const {
        TrieNode* curr = root_.get();
        for (char ch : normalizedPrefix) {
            auto it = curr->children.find(ch);
            if (it == curr->children.end()) {
                return nullptr;
            }
            curr = it->second.get();
        }
        return curr;
    }

    void collectTopK(
        const TrieNode* node,
        string& currentPhrase,
        size_t k,
        priority_queue<Suggestion, vector<Suggestion>, MinHeapComparator>& minHeap) const {
        if (node->isEnd) {
            minHeap.emplace(currentPhrase, node->frequency);
            if (minHeap.size() > k) {
                minHeap.pop();
            }
        }

        for (const auto& [ch, child] : node->children) {
            currentPhrase.push_back(ch);
            collectTopK(child.get(), currentPhrase, k, minHeap);
            currentPhrase.pop_back();
        }
    }

    unique_ptr<TrieNode> root_;
    string activeBuffer_;
    size_t totalQueries_ = 0;
};

// -------------------------------------------------------------
// Helper to print suggestion lists cleanly
// -------------------------------------------------------------
void printSuggestions(const string& label, const vector<Suggestion>& suggestions) {
    cout << label << ": [";
    for (size_t i = 0; i < suggestions.size(); ++i) {
        cout << "\"" << suggestions[i].phrase << "\" (" << suggestions[i].frequency << ")";
        if (i + 1 < suggestions.size()) {
            cout << ", ";
        }
    }
    cout << "]\n";
}

// -------------------------------------------------------------
// Driver Demo
// -------------------------------------------------------------
int main() {
    cout << "====================================================\n";
    cout << "    Search Autocomplete (Typeahead) - LLD Demo      \n";
    cout << "====================================================\n\n";

    AutocompleteEngine engine;

    // Seed initial search corpus
    engine.recordQuery("system design", 15);
    engine.recordQuery("system design interview", 25);
    engine.recordQuery("system architecture", 10);
    engine.recordQuery("systematic review", 10);
    engine.recordQuery("sync data", 8);
    engine.recordQuery("synchronous vs asynchronous", 12);

    cout << "Total indexed phrases: " << engine.getTotalQueries() << "\n\n";

    // 1. Top-K prefix suggestions & tie-breaking
    cout << "--- Test 1: Top-K Ranking & Lexicographical Tie-Breaking ---\n";
    printSuggestions("Top 3 for 'sys'", engine.suggest("sys", 3));
    printSuggestions("Top 5 for '  SYS'", engine.suggest("  SYS", 5)); // Case + leading-space normalization
    printSuggestions("Top 3 for 'system '", engine.suggest("system ", 3));
    printSuggestions("Whitespace-only '   '", engine.suggest("   ", 3));

    // 2. Interactive typing session with '#' submission promoting frequency
    cout << "\n--- Test 2: Live Keystroke Session & Frequency Update ---\n";
    printSuggestions("Type 's'", engine.inputChar('s', 3));
    printSuggestions("Type 'y'", engine.inputChar('y', 3));
    printSuggestions("Type 's'", engine.inputChar('s', 3));
    engine.resetSession();

    // Simulate user submitting "system architecture" multiple times
    for (int i = 0; i < 10; ++i) {
        for (char c : string("system architecture#")) {
            engine.inputChar(c, 3);
        }
    }
    printSuggestions("Top 3 for 'sys' after 10 searches of 'system architecture'",
                     engine.suggest("sys", 3));

    // 3. Removal & Branch Pruning
    cout << "\n--- Test 3: Removing Query & Edge Cases ---\n";
    cout << "Removing 'system design': "
         << (engine.removeQuery("system design") ? "Success" : "Failed") << "\n";
    cout << "Removing 'unknown query': "
         << (engine.removeQuery("unknown query") ? "Success" : "Failed") << "\n";
    printSuggestions("Top 3 for 'system ' after deletion", engine.suggest("system ", 3));
    printSuggestions("Prefix with no match ('xyz')", engine.suggest("xyz", 3));
    printSuggestions("Zero k ('sys', k=0)", engine.suggest("sys", 0));
    cout << "Remaining indexed phrases: " << engine.getTotalQueries() << "\n";

    return 0;
}
