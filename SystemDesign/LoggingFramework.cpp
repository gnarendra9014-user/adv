/*
 * Logging Framework (Log4j / SLF4J style) - Interview-Style Low-Level Design (LLD)
 *
 * Question:
 * Design and implement an extensible, thread-safe Logging Framework that supports:
 *   1. Multiple log severity levels: DEBUG < INFO < WARN < ERROR < FATAL.
 *   2. Global minimum log level filtering at runtime.
 *   3. Chain of Responsibility pattern for routing log events across severity handlers
 *      (including an alerting hook for FATAL events).
 *   4. Strategy pattern for pluggable log formatting:
 *      - PlainTextFormatter: Human-readable timestamped lines.
 *      - JsonFormatter: Structured JSON log output with string escaping.
 *   5. Multiple destination sinks (Appenders) with independent per-appender level filters:
 *      - ConsoleAppender: Writes formatted logs to stdout.
 *      - BufferAppender: Captures logs in memory (simulating file / audit sinks).
 *   6. Thread-safe Singleton Logger access via mutex synchronization.
 */

#include <algorithm>
#include <array>
#include <ctime>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace std;

// -------------------------------------------------------------
// Log Severity Levels & Record Model
// -------------------------------------------------------------
enum class LogLevel {
    DEBUG = 0,
    INFO = 1,
    WARN = 2,
    ERROR = 3,
    FATAL = 4
};

string logLevelToString(LogLevel level) {
    switch (level) {
        case LogLevel::DEBUG: return "DEBUG";
        case LogLevel::INFO:  return "INFO";
        case LogLevel::WARN:  return "WARN";
        case LogLevel::ERROR: return "ERROR";
        case LogLevel::FATAL: return "FATAL";
    }
    return "UNKNOWN";
}

struct LogMessage {
    LogLevel level;
    string component;
    string message;
    string timestamp;

    LogMessage(LogLevel lvl, string comp, string msg, string ts)
        : level(lvl), component(move(comp)), message(move(msg)), timestamp(move(ts)) {}
};

// -------------------------------------------------------------
// Strategy Pattern: Log Formatters
// -------------------------------------------------------------
class LogFormatter {
public:
    virtual ~LogFormatter() = default;
    virtual string format(const LogMessage& record) const = 0;
};

class PlainTextFormatter : public LogFormatter {
public:
    string format(const LogMessage& record) const override {
        return "[" + record.timestamp + "] [" + logLevelToString(record.level) +
               "] [" + record.component + "] " + record.message;
    }
};

class JsonFormatter : public LogFormatter {
public:
    string format(const LogMessage& record) const override {
        ostringstream oss;
        oss << "{\"timestamp\":\"" << escapeJson(record.timestamp) << "\","
            << "\"level\":\"" << logLevelToString(record.level) << "\","
            << "\"component\":\"" << escapeJson(record.component) << "\","
            << "\"message\":\"" << escapeJson(record.message) << "\"}";
        return oss.str();
    }

private:
    static string escapeJson(const string& input) {
        string escaped;
        escaped.reserve(input.size());
        for (char ch : input) {
            switch (ch) {
                case '\"': escaped += "\\\""; break;
                case '\\': escaped += "\\\\"; break;
                case '\n': escaped += "\\n"; break;
                case '\r': escaped += "\\r"; break;
                case '\t': escaped += "\\t"; break;
                default:   escaped.push_back(ch); break;
            }
        }
        return escaped;
    }
};

// -------------------------------------------------------------
// Appender Abstraction & Concrete Sinks
// -------------------------------------------------------------
class LogAppender {
public:
    explicit LogAppender(LogLevel minLevel = LogLevel::DEBUG,
                         shared_ptr<LogFormatter> formatter = make_shared<PlainTextFormatter>())
        : minLevel_(minLevel), formatter_(move(formatter)) {}

    virtual ~LogAppender() = default;

    void setMinLevel(LogLevel level) {
        lock_guard<mutex> lock(appenderMutex_);
        minLevel_ = level;
    }

    LogLevel getMinLevel() const {
        lock_guard<mutex> lock(appenderMutex_);
        return minLevel_;
    }

    void setFormatter(shared_ptr<LogFormatter> formatter) {
        if (!formatter) {
            return;
        }
        lock_guard<mutex> lock(appenderMutex_);
        formatter_ = move(formatter);
    }

    void append(const LogMessage& record) {
        lock_guard<mutex> lock(appenderMutex_);
        if (static_cast<int>(record.level) < static_cast<int>(minLevel_)) {
            return;
        }
        if (!formatter_) {
            return;
        }
        write(formatter_->format(record));
    }

protected:
    virtual void write(const string& formattedLine) = 0;

    mutable mutex appenderMutex_;

private:
    LogLevel minLevel_;
    shared_ptr<LogFormatter> formatter_;
};

class ConsoleAppender : public LogAppender {
public:
    using LogAppender::LogAppender;

protected:
    void write(const string& formattedLine) override {
        cout << formattedLine << "\n";
    }
};

// In-memory sink simulating file / audit log persistence
class BufferAppender : public LogAppender {
public:
    using LogAppender::LogAppender;

    vector<string> getEntries() const {
        lock_guard<mutex> lock(appenderMutex_);
        return entries_;
    }

    void clear() {
        lock_guard<mutex> lock(appenderMutex_);
        entries_.clear();
    }

protected:
    void write(const string& formattedLine) override {
        entries_.push_back(formattedLine);
    }

private:
    vector<string> entries_;
};

// -------------------------------------------------------------
// Chain of Responsibility: Severity Log Handlers
// -------------------------------------------------------------
class LogHandler {
public:
    explicit LogHandler(LogLevel handledLevel) : handledLevel_(handledLevel) {}
    virtual ~LogHandler() = default;

    shared_ptr<LogHandler> setNext(shared_ptr<LogHandler> next) {
        next_ = move(next);
        return next_;
    }

    void handle(const LogMessage& record,
                const vector<shared_ptr<LogAppender>>& appenders) const {
        if (record.level == handledLevel_) {
            dispatch(record, appenders);
            return;
        }
        if (next_) {
            next_->handle(record, appenders);
        }
    }

protected:
    virtual void dispatch(const LogMessage& record,
                          const vector<shared_ptr<LogAppender>>& appenders) const {
        for (const auto& appender : appenders) {
            if (appender) {
                appender->append(record);
            }
        }
    }

private:
    LogLevel handledLevel_;
    shared_ptr<LogHandler> next_;
};

class AlertingLogHandler : public LogHandler {
public:
    AlertingLogHandler(LogLevel handledLevel, function<void(const LogMessage&)> alertCallback)
        : LogHandler(handledLevel), alertCallback_(move(alertCallback)) {}

protected:
    void dispatch(const LogMessage& record,
                  const vector<shared_ptr<LogAppender>>& appenders) const override {
        LogHandler::dispatch(record, appenders);
        if (alertCallback_) {
            alertCallback_(record);
        }
    }

private:
    function<void(const LogMessage&)> alertCallback_;
};

// -------------------------------------------------------------
// Thread-Safe Singleton: Logger
// -------------------------------------------------------------
class Logger {
public:
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    static Logger& getInstance() {
        static Logger instance;
        return instance;
    }

    void setMinLevel(LogLevel level) {
        lock_guard<mutex> lock(mutex_);
        minLevel_ = level;
    }

    LogLevel getMinLevel() const {
        lock_guard<mutex> lock(mutex_);
        return minLevel_;
    }

    void setComponentLevel(const string& component, LogLevel level) {
        if (component.empty()) {
            return;
        }
        lock_guard<mutex> lock(mutex_);
        componentLevels_[component] = level;
    }

    bool clearComponentLevel(const string& component) {
        if (component.empty()) {
            return false;
        }
        lock_guard<mutex> lock(mutex_);
        return componentLevels_.erase(component) > 0;
    }

    void addAppender(shared_ptr<LogAppender> appender) {
        if (!appender) {
            return;
        }
        lock_guard<mutex> lock(mutex_);
        appenders_.push_back(move(appender));
    }

    bool removeAppender(const shared_ptr<LogAppender>& appender) {
        if (!appender) {
            return false;
        }
        lock_guard<mutex> lock(mutex_);
        const size_t before = appenders_.size();
        appenders_.erase(
            remove(appenders_.begin(), appenders_.end(), appender),
            appenders_.end());
        return appenders_.size() < before;
    }

    void clearAppenders() {
        lock_guard<mutex> lock(mutex_);
        appenders_.clear();
    }

    void setFatalAlertCallback(function<void(const LogMessage&)> callback) {
        lock_guard<mutex> lock(mutex_);
        fatalAlertCallback_ = move(callback);
        rebuildChain();
    }

    void log(LogLevel level, const string& component, const string& message) {
        vector<shared_ptr<LogAppender>> appendersSnapshot;
        shared_ptr<LogHandler> chainSnapshot;
        {
            lock_guard<mutex> lock(mutex_);
            LogLevel effectiveMinLevel = minLevel_;
            auto it = componentLevels_.find(component);
            if (it != componentLevels_.end()) {
                effectiveMinLevel = it->second;
            }
            if (static_cast<int>(level) < static_cast<int>(effectiveMinLevel)) {
                return;
            }
            if (appenders_.empty() || !chainHead_) {
                return;
            }
            const size_t levelIndex = static_cast<size_t>(level);
            if (levelIndex < logCounts_.size()) {
                logCounts_[levelIndex]++;
            }
            appendersSnapshot = appenders_;
            chainSnapshot = chainHead_;
        }

        LogMessage record(level, component, message, currentTimestamp());
        chainSnapshot->handle(record, appendersSnapshot);
    }

    void debug(const string& component, const string& message) {
        log(LogLevel::DEBUG, component, message);
    }

    void info(const string& component, const string& message) {
        log(LogLevel::INFO, component, message);
    }

    void warn(const string& component, const string& message) {
        log(LogLevel::WARN, component, message);
    }

    void error(const string& component, const string& message) {
        log(LogLevel::ERROR, component, message);
    }

    void fatal(const string& component, const string& message) {
        log(LogLevel::FATAL, component, message);
    }

    void printStats() const {
        array<size_t, 5> countsSnapshot{};
        {
            lock_guard<mutex> lock(mutex_);
            countsSnapshot = logCounts_;
        }

        size_t total = 0;
        cout << "\n--- Logger Stats (Dispatched Messages) ---\n";
        for (size_t i = 0; i < countsSnapshot.size(); ++i) {
            LogLevel lvl = static_cast<LogLevel>(i);
            cout << "  " << logLevelToString(lvl) << ": " << countsSnapshot[i] << "\n";
            total += countsSnapshot[i];
        }
        cout << "  TOTAL: " << total << "\n";
        cout << "------------------------------------------\n";
    }

    void resetStats() {
        lock_guard<mutex> lock(mutex_);
        logCounts_.fill(0);
    }

private:
    Logger() : minLevel_(LogLevel::INFO) {
        rebuildChain();
    }

    void rebuildChain() {
        auto debugHandler = make_shared<LogHandler>(LogLevel::DEBUG);
        auto infoHandler  = make_shared<LogHandler>(LogLevel::INFO);
        auto warnHandler  = make_shared<LogHandler>(LogLevel::WARN);
        auto errorHandler = make_shared<LogHandler>(LogLevel::ERROR);
        auto fatalHandler = make_shared<AlertingLogHandler>(LogLevel::FATAL, fatalAlertCallback_);

        debugHandler->setNext(infoHandler)
                    ->setNext(warnHandler)
                    ->setNext(errorHandler)
                    ->setNext(fatalHandler);

        chainHead_ = move(debugHandler);
    }

    static string currentTimestamp() {
        time_t now = time(nullptr);
        tm localTm{};
#ifdef _WIN32
        localtime_s(&localTm, &now);
#else
        localtime_r(&now, &localTm);
#endif
        ostringstream oss;
        oss << put_time(&localTm, "%Y-%m-%d %H:%M:%S");
        return oss.str();
    }

    mutable mutex mutex_;
    LogLevel minLevel_;
    unordered_map<string, LogLevel> componentLevels_;
    array<size_t, 5> logCounts_{};
    vector<shared_ptr<LogAppender>> appenders_;
    shared_ptr<LogHandler> chainHead_;
    function<void(const LogMessage&)> fatalAlertCallback_;
};

// -------------------------------------------------------------
// Driver Demo
// -------------------------------------------------------------
int main() {
    Logger& logger = Logger::getInstance();

    cout << "====================================================\n";
    cout << "         Logging Framework - System Design          \n";
    cout << "====================================================\n\n";

    auto consoleSink = make_shared<ConsoleAppender>(LogLevel::DEBUG, make_shared<PlainTextFormatter>());
    auto auditJsonSink = make_shared<BufferAppender>(LogLevel::ERROR, make_shared<JsonFormatter>());

    logger.addAppender(consoleSink);
    logger.addAppender(auditJsonSink);
    logger.setFatalAlertCallback([](const LogMessage& record) {
        cout << ">>> [ALERT TRIGGERED] Component=" << record.component
             << " Message=\"" << record.message << "\" <<<\n";
    });

    // 1. Global level filtering (default INFO suppresses DEBUG)
    cout << "--- Test 1: Global INFO Level Filtering ---\n";
    logger.debug("Cache", "Looking up key user:42"); // Suppressed globally
    logger.info("AuthService", "User login succeeded");
    logger.warn("RateLimiter", "Client approaching request quota");

    // 2. Lowering global level to DEBUG
    cout << "\n--- Test 2: Runtime Level Change to DEBUG ---\n";
    logger.setMinLevel(LogLevel::DEBUG);
    logger.debug("Database", "Executing prepared statement");

    // 3. ERROR & FATAL routing + per-appender filter + JSON escaping
    cout << "\n--- Test 3: ERROR / FATAL, Audit JSON Sink & Alerting ---\n";
    logger.error("PaymentGateway", "Timeout on \"charge\" call\nRetry scheduled");
    logger.fatal("Kernel", "Out of memory: shutting down worker");

    cout << "\nAudit JSON Sink Entries (ERROR+ only, count="
         << auditJsonSink->getEntries().size() << "):\n";
    for (const string& entry : auditJsonSink->getEntries()) {
        cout << "  " << entry << "\n";
    }

    // 4. Swapping formatter strategy at runtime
    cout << "\n--- Test 4: Runtime Formatter Swap to JSON on Console ---\n";
    consoleSink->setFormatter(make_shared<JsonFormatter>());
    logger.info("Metrics", "Heartbeat OK");

    // 5. Removing an individual appender
    cout << "\n--- Test 5: Remove Individual Appender ---\n";
    cout << "Removed auditJsonSink: "
         << (logger.removeAppender(auditJsonSink) ? "true" : "false") << "\n";
    cout << "Removed auditJsonSink again: "
         << (logger.removeAppender(auditJsonSink) ? "true" : "false") << "\n";
    cout << "Removed nullptr: "
         << (logger.removeAppender(nullptr) ? "true" : "false") << "\n";
    logger.error("AuthService", "Post-removal error should not hit audit sink");
    cout << "Audit JSON Sink entry count after post-removal error: "
         << auditJsonSink->getEntries().size() << " (expected 2)\n";

    // 6. Per-component log level override
    cout << "\n--- Test 6: Per-Component Log Level Override ---\n";
    logger.setMinLevel(LogLevel::WARN);
    logger.setComponentLevel("Database", LogLevel::DEBUG);
    logger.setComponentLevel("RateLimiter", LogLevel::ERROR);
    logger.info("AuthService", "Suppressed by global WARN");
    logger.debug("Database", "Allowed by Database=DEBUG override");
    logger.warn("RateLimiter", "Suppressed by RateLimiter=ERROR override");
    logger.error("RateLimiter", "Allowed by RateLimiter=ERROR override");

    // 7. Clearing a per-component log level override
    cout << "\n--- Test 7: Clear Per-Component Log Level Override ---\n";
    cout << "Cleared Database override: "
         << (logger.clearComponentLevel("Database") ? "true" : "false") << "\n";
    cout << "Cleared Database override again: "
         << (logger.clearComponentLevel("Database") ? "true" : "false") << "\n";
    cout << "Cleared empty component: "
         << (logger.clearComponentLevel("") ? "true" : "false") << "\n";
    logger.debug("Database", "Suppressed again by global WARN");
    logger.warn("Database", "Allowed by global WARN after clearing override");

    // 8. Dispatched log statistics per severity
    logger.printStats();

    // 9. Resetting statistics counters
    cout << "\n--- Test 9: Reset Logger Stats ---\n";
    logger.resetStats();
    logger.printStats();

    // Verify Singleton identity
    cout << "\nSingleton check (&Logger::getInstance() == &logger): "
         << ((&Logger::getInstance() == &logger) ? "PASS" : "FAIL") << "\n";

    return 0;
}
