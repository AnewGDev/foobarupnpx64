#pragma once
// Minimal blocking client for the MPD protocol. No foobar2000 or Windows types here, so that it can
// be tested on Linux against a real MPD.

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mpd {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Aborted : Error {
    Aborted() : Error("Operation cancelled") {}
};

// The server answered with "ACK [code@index] {command} message".
struct AckError : Error {
    static constexpr int password = 3, permission = 4, no_exist = 50;
    AckError(int code, const std::string& message) : Error(message), code(code) {}
    const int code;
};

struct ServerConfig {
    std::string host;
    uint16_t port = 6600;
    std::string password;
    int timeout_ms = 10000;
};

using Pair = std::pair<std::string, std::string>;
using Response = std::vector<Pair>;

// Quotes a command argument. Throws Error if it holds a line break, which would start a new command.
std::string quote(std::string_view arg);

// Quotes a string inside a filter expression. The expression itself must still go through quote().
std::string filter_quote(std::string_view value);

class Client {
public:
    // Connects and authenticates. `aborted` is polled while waiting on the network.
    Client(const ServerConfig& config, std::function<bool()> aborted = {});
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    Response command(const std::string& line);
    // Runs the commands in order, stopping at the first error. Large batches are split.
    void command_list(const std::vector<std::string>& lines);

    const std::string& version() const { return m_version; }

private:
    void connect(const ServerConfig& config);
    void close();
    void wait(bool for_write);
    void send(std::string_view data);
    std::string read_line();
    Response read_response();

    std::function<bool()> m_aborted;
    int m_timeout_ms;
    std::intptr_t m_socket = -1;
    std::string m_buffer;
    size_t m_buffer_pos = 0;
    std::string m_version;
};

} // namespace mpd
