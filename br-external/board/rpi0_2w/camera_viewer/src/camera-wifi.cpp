#include <array>
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <termios.h>
#include <unistd.h>
#include <vector>
#include <sys/stat.h>
#include <sys/wait.h>

namespace {

using Digest = std::array<std::uint8_t, 20>;
using Sha1State = std::array<std::uint32_t, 5>;

void sha1_compress(Sha1State& state, const std::uint8_t* block) {
        std::array<std::uint32_t, 80> w{};
        for (int i = 0; i < 16; ++i) {
            const auto p = static_cast<std::size_t>(i) * 4;
            w[i] = (std::uint32_t(block[p]) << 24) | (std::uint32_t(block[p + 1]) << 16) |
                   (std::uint32_t(block[p + 2]) << 8) | std::uint32_t(block[p + 3]);
        }
        for (int i = 16; i < 80; ++i)
            w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        auto [h0, h1, h2, h3, h4] = state;
        auto a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            const auto temp = std::rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = std::rotl(b, 30); b = a; a = temp;
        }
        state = {h0 + a, h1 + b, h2 + c, h3 + d, h4 + e};
}

Digest sha1_finish_one_block(Sha1State state, std::span<const std::uint8_t> message,
                             std::uint64_t previous_bytes) {
    // Both PBKDF2 messages are short enough to finish in one SHA-1 block.
    std::array<std::uint8_t, 64> block{};
    std::copy(message.begin(), message.end(), block.begin());
    block[message.size()] = 0x80;
    const auto bit_length = (previous_bytes + message.size()) * 8;
    for (int shift = 56; shift >= 0; shift -= 8)
        block[56 + (56 - shift) / 8] = static_cast<std::uint8_t>(bit_length >> shift);
    sha1_compress(state, block.data());
    Digest result{};
    const auto& words = state;
    for (std::size_t i = 0; i < words.size(); ++i)
        for (int j = 0; j < 4; ++j)
            result[i * 4 + j] = static_cast<std::uint8_t>(words[i] >> (24 - 8 * j));
    return result;
}

class HmacSha1 {
public:
    explicit HmacSha1(const std::string& key) {
        std::array<std::uint8_t, 64> key_block{};
        std::copy(key.begin(), key.end(), key_block.begin());
        std::array<std::uint8_t, 64> inner_pad{}, outer_pad{};
        for (std::size_t i = 0; i < 64; ++i) {
            inner_pad[i] = key_block[i] ^ 0x36;
            outer_pad[i] = key_block[i] ^ 0x5c;
        }
        inner_state_ = initial_state();
        outer_state_ = initial_state();
        sha1_compress(inner_state_, inner_pad.data());
        sha1_compress(outer_state_, outer_pad.data());
    }

    Digest operator()(std::span<const std::uint8_t> message) const {
        const auto inner_hash = sha1_finish_one_block(inner_state_, message, 64);
        return sha1_finish_one_block(outer_state_, inner_hash, 64);
    }

private:
    static Sha1State initial_state() {
        return {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    }
    Sha1State inner_state_{};
    Sha1State outer_state_{};
};

std::string hex(const std::string& value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() * 2);
    for (unsigned char c : value) {
        result.push_back(digits[c >> 4]);
        result.push_back(digits[c & 0x0f]);
    }
    return result;
}

std::string derive_psk(const std::string& passphrase, const std::string& ssid) {
    std::string result;
    const HmacSha1 hmac(passphrase);
    for (std::uint32_t block = 1; block <= 2; ++block) {
        std::vector<std::uint8_t> salt(ssid.begin(), ssid.end());
        salt.push_back(static_cast<std::uint8_t>(block >> 24));
        salt.push_back(static_cast<std::uint8_t>(block >> 16));
        salt.push_back(static_cast<std::uint8_t>(block >> 8));
        salt.push_back(static_cast<std::uint8_t>(block));
        auto u = hmac(salt);
        auto accum = u;
        for (int iteration = 1; iteration < 4096; ++iteration) {
            u = hmac(u);
            for (std::size_t i = 0; i < accum.size(); ++i) accum[i] ^= u[i];
            if (iteration % 512 == 0) std::cout << '.' << std::flush;
        }
        for (auto byte : accum) {
            static constexpr char digits[] = "0123456789abcdef";
            result.push_back(digits[byte >> 4]);
            result.push_back(digits[byte & 0x0f]);
        }
    }
    return result.substr(0, 64);
}

bool read_terminal_line(int fd, std::string& value, bool hide_input) {
    termios original{};
    const bool is_terminal = ::tcgetattr(fd, &original) == 0;
    if (hide_input && !is_terminal) {
        std::cerr << "Password input requires a terminal (/dev/tty)\n";
        return false;
    }
    if (hide_input) {
        auto hidden = original;
        hidden.c_lflag &= ~ECHO;
        if (::tcsetattr(fd, TCSANOW, &hidden) != 0) {
            perror("disable terminal echo");
            return false;
        }
    }

    value.clear();
    bool received_line = false;
    for (;;) {
        char ch = 0;
        const auto count = ::read(fd, &ch, 1);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        if (ch == '\n' || ch == '\r') {
            received_line = true;
            break;
        }
        value.push_back(ch);
    }
    if (hide_input && ::tcsetattr(fd, TCSANOW, &original) != 0) {
        perror("restore terminal echo");
        return false;
    }
    return received_line;
}

int run_service(const char* action) {
    const pid_t child = ::fork();
    if (child == 0) {
        ::execl("/etc/init.d/S40camera-wifi", "S40camera-wifi", action, nullptr);
        _exit(127);
    }
    if (child < 0) return 1;
    int status = 0;
    if (::waitpid(child, &status, 0) < 0) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

int configure() {
    std::string ssid, passphrase;
    const int tty = ::open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (tty < 0) { perror("open controlling terminal"); return 1; }
    std::cout << "Wi-Fi network name (SSID): " << std::flush;
    if (!read_terminal_line(tty, ssid, false) || ssid.empty() || ssid.size() > 32) {
        std::cerr << "SSID must contain 1 to 32 bytes\n";
        ::close(tty);
        return 1;
    }
    std::cout << "Wi-Fi password: " << std::flush;
    if (!read_terminal_line(tty, passphrase, true)) {
        std::cerr << "Could not read the password\n";
        ::close(tty);
        return 1;
    }
    ::close(tty);
    std::cout << "\nPassword received.\n" << std::flush;
    if (passphrase.size() < 8 || passphrase.size() > 63) {
        std::cerr << "WPA2 passwords must contain 8 to 63 bytes\n";
        return 1;
    }

    const std::string path = "/data/wpa_supplicant.conf";
    const std::string temporary = path + ".tmp";
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) { perror("open Wi-Fi config"); return 1; }
    std::cout << "Deriving WPA2 key" << std::flush;
    const auto psk = derive_psk(passphrase, ssid);
    std::cout << " done\nSaving credentials... " << std::flush;
    const std::string contents = "network={\n    ssid=" + hex(ssid) + "\n    psk=" + psk + "\n}\n";
    const auto written = ::write(fd, contents.data(), contents.size());
    const bool saved = written == static_cast<ssize_t>(contents.size()) && ::fsync(fd) == 0;
    ::fchmod(fd, 0600);
    ::close(fd);
    std::fill(passphrase.begin(), passphrase.end(), '\0');
    if (!saved || ::rename(temporary.c_str(), path.c_str()) != 0) {
        perror("save Wi-Fi config");
        ::unlink(temporary.c_str());
        return 1;
    }
    std::cout << "done\nReconnecting to Wi-Fi (this may take a few seconds)...\n" << std::flush;
    if (run_service("restart") != 0) {
        std::cerr << "Credentials saved, but Wi-Fi restart failed\n";
        return 1;
    }
    std::cout << "Wi-Fi credentials saved. Check the address with: camera-wifi status\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: camera-wifi {configure|status|restart}\n";
        return 1;
    }
    const std::string action = argv[1];
    if (action == "configure") return configure();
    if (action == "status" || action == "restart") return run_service(action.c_str());
    std::cerr << "Usage: camera-wifi {configure|status|restart}\n";
    return 1;
}
