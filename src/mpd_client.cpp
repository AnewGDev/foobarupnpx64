#include "mpd_client.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mpd {
namespace {

#ifdef _WIN32
using socket_t = SOCKET;
int poll_socket(pollfd* fd, int ms) { return WSAPoll(fd, 1, ms); }
void close_socket(socket_t s) { closesocket(s); }
bool set_nonblocking(socket_t s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}
bool would_block() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
}
constexpr int send_flags = 0;

struct NetworkInit {
    NetworkInit() {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw Error("Réseau Windows indisponible");
    }
    ~NetworkInit() { WSACleanup(); }
};
void init_network() { static NetworkInit init; }
#else
using socket_t = int;
int poll_socket(pollfd* fd, int ms) { return poll(fd, 1, ms); }
void close_socket(socket_t s) { ::close(s); }
bool set_nonblocking(socket_t s) { return fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK) == 0; }
bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }
constexpr int send_flags = MSG_NOSIGNAL;
void init_network() {}
#endif

constexpr size_t max_line_length = 1 << 20;
constexpr size_t max_batch_bytes = 256 * 1024; // MPD's max_command_list_size defaults to 2 MiB

[[noreturn]] void throw_ack(const std::string& line) {
    // ACK [error@command_listNum] {current_command} message_text
    int code = 0;
    std::string message = line;
    if (const auto open = line.find('['); open != std::string::npos) code = std::atoi(line.c_str() + open + 1);
    if (const auto brace = line.find("} "); brace != std::string::npos) message = line.substr(brace + 2);
    throw AckError(code, "MPD : " + message);
}

} // namespace

std::string quote(std::string_view arg) {
    std::string out = "\"";
    for (const char c : arg) {
        if (c == '\n' || c == '\r' || c == '\0') throw Error("Caractère interdit dans une commande MPD");
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out += '"';
}

std::string filter_quote(std::string_view value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out += '"';
}

Client::Client(const ServerConfig& config, std::function<bool()> aborted)
    : m_aborted(std::move(aborted)), m_timeout_ms(config.timeout_ms) {
    if (config.host.empty()) throw Error("L'adresse du serveur MPD n'est pas configurée");
    init_network();
    try {
        connect(config);
        const std::string greeting = read_line();
        constexpr std::string_view prefix = "OK MPD ";
        if (greeting.compare(0, prefix.size(), prefix) != 0) throw Error("Le serveur contacté n'est pas un serveur MPD");
        m_version = greeting.substr(prefix.size());
        if (!config.password.empty()) command("password " + quote(config.password));
    } catch (...) {
        close();
        throw;
    }
}

Client::~Client() { close(); }

void Client::close() {
    if (m_socket != -1) close_socket(static_cast<socket_t>(m_socket));
    m_socket = -1;
}

void Client::connect(const ServerConfig& config) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(config.host.c_str(), std::to_string(config.port).c_str(), &hints, &found) != 0 || !found)
        throw Error("Serveur introuvable : " + config.host);
    const std::unique_ptr<addrinfo, void (*)(addrinfo*)> addresses(found, [](addrinfo* a) { freeaddrinfo(a); });

    for (const addrinfo* a = found; a; a = a->ai_next) {
        const socket_t s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == static_cast<socket_t>(-1)) continue;
        m_socket = static_cast<std::intptr_t>(s);
        if (set_nonblocking(s)) {
            if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0) return;
            if (would_block()) {
                try {
                    wait(true);
                    int error = 0;
                    socklen_t size = sizeof(error);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 && error == 0) return;
                } catch (const Aborted&) {
                    throw;
                } catch (const Error&) {
                    // Timed out: try the next address.
                }
            }
        }
        close();
    }
    throw Error("Connexion impossible à " + config.host + ":" + std::to_string(config.port));
}

void Client::wait(bool for_write) {
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(m_timeout_ms);
    for (;;) {
        if (m_aborted && m_aborted()) throw Aborted();
        pollfd fd{};
        fd.fd = static_cast<socket_t>(m_socket);
        fd.events = for_write ? POLLOUT : POLLIN;
        if (poll_socket(&fd, 100) > 0) return; // errors surface in the following send/recv
        if (clock::now() >= deadline) throw Error("Le serveur MPD ne répond pas");
    }
}

void Client::send(std::string_view data) {
    while (!data.empty()) {
        const auto chunk = static_cast<int>(std::min<size_t>(data.size(), 64 * 1024));
        const auto sent = ::send(static_cast<socket_t>(m_socket), data.data(), chunk, send_flags);
        if (sent > 0) data.remove_prefix(static_cast<size_t>(sent));
        else if (would_block()) wait(true);
        else throw Error("Connexion à MPD perdue");
    }
}

std::string Client::read_line() {
    for (size_t scanned = m_buffer_pos;;) {
        if (const auto end = m_buffer.find('\n', scanned); end != std::string::npos) {
            std::string line = m_buffer.substr(m_buffer_pos, end - m_buffer_pos);
            m_buffer_pos = end + 1;
            return line;
        }
        m_buffer.erase(0, m_buffer_pos);
        m_buffer_pos = 0;
        scanned = m_buffer.size();
        if (scanned > max_line_length) throw Error("Réponse MPD invalide");

        char data[16 * 1024];
        const auto received = ::recv(static_cast<socket_t>(m_socket), data, sizeof(data), 0);
        if (received > 0) m_buffer.append(data, static_cast<size_t>(received));
        else if (received < 0 && would_block()) wait(false);
        else throw Error("Connexion à MPD perdue");
    }
}

Response Client::read_response() {
    Response response;
    for (;;) {
        std::string line = read_line();
        if (line == "OK") return response;
        if (line.compare(0, 4, "ACK ") == 0) throw_ack(line);
        if (const auto colon = line.find(": "); colon != std::string::npos)
            response.emplace_back(line.substr(0, colon), line.substr(colon + 2));
    }
}

Response Client::command(const std::string& line) {
    send(line + "\n");
    return read_response();
}

void Client::command_list(const std::vector<std::string>& lines) {
    for (size_t i = 0; i < lines.size();) {
        std::string batch = "command_list_begin\n";
        while (i < lines.size() && batch.size() < max_batch_bytes) batch += lines[i++] + "\n";
        send(batch + "command_list_end\n");
        read_response();
    }
}

} // namespace mpd
