#include <httplib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <coroutine>
#include <ctime>
#include <cstdint>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <format>
#include <functional>
#include <generator>
#include <ifaddrs.h>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <stdexcept>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <spawn.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <arpa/inet.h>
#include <fcntl.h>

extern char** environ;

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr std::string_view media_dir = "/data/media";
constexpr std::string_view password_file = "/data/camera-web.password";
constexpr std::string_view preview_service = "/etc/init.d/S99camera-viewer";
constexpr std::string_view capture_log = "/var/log/camera-capture.log";
constexpr std::uintmax_t reserve_bytes = 48ull * 1024 * 1024;
constexpr auto camera_warmup = 5s;

std::mutex camera_mutex;
std::mutex state_mutex;
pid_t recording_pid = -1;
std::string recording_path;

const std::string page = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>WiFi Camera</title>
<style>
:root{color-scheme:dark;--bg:#101511;--panel:#1b241d;--line:#344438;--text:#edf5ed;--muted:#a8b8aa;--accent:#a9df75;--danger:#ff8f7a}
*{box-sizing:border-box}body{margin:0;background:radial-gradient(ellipse at top,#27352a,var(--bg) 60%);color:var(--text);font:16px/1.45 system-ui,sans-serif}
main{width:min(980px,100%);margin:auto;padding:28px 18px 60px}header{display:flex;align-items:end;justify-content:space-between;gap:12px;margin-bottom:22px}h1{font-size:clamp(28px,6vw,42px);line-height:1;margin:0}h2{font-size:19px;margin:0 0 14px}.eyebrow{color:var(--accent);text-transform:uppercase;letter-spacing:.14em;font-size:12px;font-weight:700;margin-bottom:8px}.muted{color:var(--muted)}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:14px}.card{background:color-mix(in srgb,var(--panel),transparent 5%);border:1px solid var(--line);border-radius:18px;padding:18px;box-shadow:0 12px 36px #0003}.status{display:flex;justify-content:space-between;gap:12px;align-items:center}.pill{border:1px solid var(--line);border-radius:99px;padding:6px 11px;color:var(--accent);font-size:13px;white-space:nowrap}.actions{display:flex;flex-wrap:wrap;gap:10px;margin-top:16px}button{border:0;border-radius:12px;background:var(--accent);color:#15200f;padding:12px 16px;font-weight:750;font-size:15px;cursor:pointer}button.secondary{background:#344438;color:var(--text)}button.danger{background:#63372f;color:#ffe8e2}button:disabled{opacity:.5;cursor:wait}.storage{height:8px;background:#111a13;border-radius:8px;overflow:hidden;margin-top:12px}.storage span{display:block;height:100%;width:0;background:var(--accent)}
.files{margin-top:16px}.file{display:grid;grid-template-columns:110px 1fr auto;gap:14px;align-items:center;padding:12px 0;border-top:1px solid var(--line)}.thumb{width:110px;height:76px;background:#0b0e0b;object-fit:cover;border-radius:10px}.file-name{font-weight:650;word-break:break-all}.file-meta{font-size:13px;color:var(--muted);margin-top:3px}.links{display:flex;gap:8px;align-items:center}.links a,.links button{font-size:13px;padding:8px 10px;text-decoration:none}.links a{background:#344438;border-radius:9px;color:var(--text)}.links button{background:#63372f;color:#ffe8e2}.empty{padding:24px 4px;color:var(--muted)}#message{min-height:24px;color:var(--accent);margin-top:12px;font-size:14px}
@media(max-width:640px){.grid{grid-template-columns:1fr}.file{grid-template-columns:78px 1fr}.thumb{width:78px;height:64px}.links{grid-column:2}.status{align-items:flex-start;flex-direction:column}}
</style></head>
<body><main>
<header><div><div class="eyebrow">OV5647 · local camera</div><h1>WiFi Camera</h1></div><div class="pill" id="network">Connecting…</div></header>
<section class="grid">
<div class="card"><div class="status"><div><h2>Capture</h2><div class="muted">Photos are saved at full sensor resolution.</div></div><span class="pill" id="cameraState">Ready</span></div>
<div class="actions"><button id="photo">Take photo</button><button class="secondary" id="record">Start video</button><button class="danger" id="stop" hidden>Stop video</button></div><div id="message"></div></div>
<div class="card"><h2>Storage</h2><div class="status"><span class="muted">Available on SD</span><strong id="free">—</strong></div><div class="storage"><span id="bar"></span></div><div class="muted" id="storageNote" style="margin-top:9px">Files stay on the camera until deleted.</div></div>
</section>
<section class="card files"><div class="status"><div><h2>Gallery</h2><div class="muted">Original files, ready to download.</div></div><span class="pill" id="count">0 files</span></div><div id="files" class="empty">Loading gallery…</div></section>
</main><script>
const $=id=>document.getElementById(id);let busy=false;
function esc(s){return String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]))}
function fmt(n){if(n<1024)return n+' B';if(n<1048576)return (n/1024).toFixed(1)+' KiB';if(n<1073741824)return (n/1048576).toFixed(1)+' MiB';return (n/1073741824).toFixed(2)+' GiB'}
async function api(url,method='GET',body){const r=await fetch(url,{method,headers:body?{'Content-Type':'application/json'}:{},body:body?JSON.stringify(body):undefined});const d=await r.json();if(!r.ok)throw Error(d.error||r.statusText);return d}
async function refresh(){try{const [s,f]=await Promise.all([api('/api/status'),api('/api/files')]);$('network').textContent=s.ip?'Wi-Fi · '+s.ip:'Wi-Fi not connected';$('cameraState').textContent=s.recording?'Recording':'Ready';$('record').hidden=s.recording;$('stop').hidden=!s.recording;$('photo').disabled=busy||s.recording;$('record').disabled=busy||s.recording;$('stop').disabled=busy;$('free').textContent=fmt(s.free_bytes)+' free';$('bar').style.width=Math.max(2,Math.min(100,s.used_percent))+'%';$('storageNote').textContent=fmt(s.used_bytes)+' used · media stored on SD';$('count').textContent=f.files.length+' file'+(f.files.length===1?'':'s');renderFiles(f.files)}catch(e){$('network').textContent='Camera offline';}}
function renderFiles(files){const host=$('files');if(!files.length){host.className='empty';host.textContent='No photos or videos yet. Take the first one above.';return}host.className='';host.innerHTML=files.map(x=>{const img=x.kind==='photo'?`<img class="thumb" loading="lazy" src="/files/${encodeURIComponent(x.name)}" alt="">`:'<div class="thumb" style="display:grid;place-items:center;color:#a9df75">VIDEO</div>';return `<article class="file">${img}<div><div class="file-name">${esc(x.name)}</div><div class="file-meta">${esc(x.time)} · ${fmt(x.bytes)}</div></div><div class="links"><a href="/files/${encodeURIComponent(x.name)}" download>Download</a><button onclick="removeFile('${esc(x.name)}')">Delete</button></div></article>`}).join('')}
async function action(path,label){if(busy)return;busy=true;$('message').textContent=label+'…';await refresh();try{const d=await api(path,'POST');$('message').textContent=d.message||'Done';}catch(e){$('message').textContent=e.message}finally{busy=false;await refresh()}}
async function removeFile(name){if(!confirm('Delete '+name+' from the camera?'))return;try{await api('/api/delete','POST',{name});await refresh()}catch(e){$('message').textContent=e.message}}
$('photo').onclick=()=>action('/api/photo','Capturing full-resolution photo');$('record').onclick=()=>action('/api/video/start','Warming up camera before recording');$('stop').onclick=()=>action('/api/video/stop','Stopping video');refresh();setInterval(refresh,3000);
</script></body></html>)HTML";

std::string json_escape(std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (const unsigned char c : value) {
        switch (c) {
        case '"': escaped += "\\\""; break;
        case '\\': escaped += "\\\\"; break;
        case '\b': escaped += "\\b"; break;
        case '\f': escaped += "\\f"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default:
            if (c < 0x20) escaped += std::format("\\u{:04x}", static_cast<unsigned int>(c));
            else escaped.push_back(static_cast<char>(c));
        }
    }
    return escaped;
}

std::string json_error(std::string_view message) {
    return std::format(R"({{"error":"{}"}})", json_escape(message));
}

void send_json(httplib::Response& response, std::string body, int status = 200) {
    response.status = status;
    response.set_content(std::move(body), "application/json; charset=utf-8");
    response.set_header("Cache-Control", "no-store");
}

std::string base64_decode(std::string_view input) {
    static constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    unsigned int buffer = 0;
    int bits = 0;
    for (char c : input) {
        if (c == '=') break;
        const auto pos = alphabet.find(c);
        if (pos == std::string_view::npos) return {};
        buffer = (buffer << 6) | static_cast<unsigned int>(pos);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<char>((buffer >> bits) & 0xff));
        }
    }
    return result;
}

bool authorized(const httplib::Request& request) {
    const std::string header = request.get_header_value("Authorization");
    if (!header.starts_with("Basic ")) return false;
    const auto decoded = base64_decode(std::string_view(header).substr(6));
    if (!decoded.starts_with("camera:")) return false;
    std::ifstream input(password_file.data());
    std::string expected;
    std::getline(input, expected);
    const std::string provided = decoded.substr(7);
    if (expected.empty() || expected.size() != provided.size()) return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        difference |= static_cast<unsigned char>(expected[i] ^ provided[i]);
    return difference == 0;
}

bool require_auth(const httplib::Request& request, httplib::Response& response) {
    if (authorized(request)) return true;
    response.status = 401;
    response.set_header("WWW-Authenticate", "Basic realm=\"WiFi Camera\", charset=\"UTF-8\"");
    response.set_header("Cache-Control", "no-store");
    return false;
}

bool valid_name(std::string_view name) {
    const auto separator = name.rfind('.');
    if (separator == std::string_view::npos || separator == 0)
        return false;

    const auto stem = name | std::views::take(separator);
    const auto is_allowed = [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '.' || c == '-';
    };
    if (!std::ranges::all_of(stem, is_allowed))
        return false;

    const auto extension = name.substr(separator + 1);
    const auto equals_ignore_case = [](std::string_view lhs, std::string_view rhs) {
        return lhs.size() == rhs.size() && std::ranges::equal(lhs, rhs, [](unsigned char a, unsigned char b) {
            return std::tolower(a) == std::tolower(b);
        });
    };
    return equals_ignore_case(extension, "jpg") || equals_ignore_case(extension, "jpeg") ||
           equals_ignore_case(extension, "h264");
}

std::string url_decode(std::string_view value) {
    auto hex_value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const int high = hex_value(value[i + 1]);
            const int low = hex_value(value[i + 2]);
            if (high < 0 || low < 0) return {};
            result.push_back(static_cast<char>((high << 4) | low));
            i += 2;
        } else if (value[i] == '+') {
            result.push_back(' ');
        } else {
            result.push_back(value[i]);
        }
    }
    return result;
}

struct MediaFile {
    std::string name;
    std::string kind;
    std::uintmax_t bytes;
    std::time_t modified;
};

std::vector<MediaFile> list_media() {
    std::vector<MediaFile> files;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(media_dir, ec)) {
        const auto name = entry.path().filename().string();
        if (!valid_name(name) || !entry.is_regular_file(ec)) continue;
        const auto size = entry.file_size(ec);
        if (ec) { ec.clear(); continue; }
        const auto time = fs::last_write_time(entry.path(), ec);
        if (ec) { ec.clear(); continue; }
        const auto system_time = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            time - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        files.push_back({name, name.ends_with(".jpg") || name.ends_with(".jpeg") ? "photo" : "video",
                         size, std::chrono::system_clock::to_time_t(system_time)});
    }
    std::ranges::sort(files, std::ranges::greater{}, &MediaFile::modified);
    return files;
}

std::string format_time(std::time_t value) {
    std::tm local{};
    localtime_r(&value, &local);
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.tm_year + 1900, local.tm_mon + 1,
                       local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
}

struct SpaceInfo { std::uint64_t free = 0, used = 0, total = 0; };

SpaceInfo storage_info() {
    struct statvfs data{};
    if (::statvfs(media_dir.data(), &data) != 0) return {};
    SpaceInfo info;
    info.total = static_cast<std::uint64_t>(data.f_blocks) * data.f_frsize;
    info.free = static_cast<std::uint64_t>(data.f_bavail) * data.f_frsize;
    info.used = info.total - std::min(info.total, info.free);
    return info;
}

std::string local_ip() {
    ifaddrs* raw_list = nullptr;
    if (::getifaddrs(&raw_list) != 0) return {};
    const std::unique_ptr<ifaddrs, decltype(&::freeifaddrs)> list(raw_list, &::freeifaddrs);
    std::string address;
    for (auto* item = list.get(); item; item = item->ifa_next) {
        if (!item->ifa_addr || item->ifa_addr->sa_family != AF_INET || std::string_view(item->ifa_name) != "wlan0") continue;
        std::array<char, INET_ADDRSTRLEN> buffer{};
        auto* addr = reinterpret_cast<sockaddr_in*>(item->ifa_addr);
        if (::inet_ntop(AF_INET, &addr->sin_addr, buffer.data(), buffer.size())) address = buffer.data();
        break;
    }
    return address;
}

bool recording_is_active() {
    std::lock_guard lock(state_mutex);
    return recording_pid > 0 && ::kill(recording_pid, 0) == 0;
}

void reap_finished_recording() {
    std::lock_guard lock(state_mutex);
    if (recording_pid > 0) {
        int status = 0;
        const auto result = ::waitpid(recording_pid, &status, WNOHANG);
        if (result == recording_pid || (result < 0 && errno == ECHILD)) {
            recording_pid = -1;
            recording_path.clear();
        }
    }
}

void set_recording(pid_t pid, std::string path) {
    std::lock_guard lock(state_mutex);
    recording_pid = pid;
    recording_path = std::move(path);
}

std::pair<pid_t, std::string> get_recording() {
    std::lock_guard lock(state_mutex);
    return {recording_pid, recording_path};
}

std::string timestamp_name(std::string_view extension) {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_r(&now, &local);
    return std::format("{:04}{:02}{:02}-{:02}{:02}{:02}{}", local.tm_year + 1900, local.tm_mon + 1,
                       local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, extension);
}

pid_t spawn_logged(std::span<const std::string> arguments, const char* log_path) {
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    std::ranges::transform(arguments, std::back_inserter(argv), [](const auto& argument) {
        return const_cast<char*>(argument.c_str()); // POSIX spawn's argv interface is not const-correct.
    });
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) return -1;
    int error = ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log_path,
        O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (error == 0) error = ::posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    pid_t child = -1;
    if (error == 0)
        error = ::posix_spawn(&child, arguments.front().c_str(), &actions, nullptr, argv.data(), environ);
    ::posix_spawn_file_actions_destroy(&actions);
    return error == 0 ? child : -1;
}

bool run_command(std::initializer_list<std::string> arguments, const char* log_path, int timeout_seconds = 0) {
    const pid_t child = spawn_logged(std::span<const std::string>(arguments.begin(), arguments.size()), log_path);
    if (child < 0) return false;
    const auto deadline = timeout_seconds > 0 ? std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds)
                                               : std::chrono::steady_clock::time_point::max();
    int status = 0;
    while (true) {
        const auto result = ::waitpid(child, &status, WNOHANG);
        if (result == child) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (result < 0) return false;
        if (std::chrono::steady_clock::now() >= deadline) {
            ::kill(child, SIGTERM);
            std::this_thread::sleep_for(200ms);
            ::kill(child, SIGKILL);
            ::waitpid(child, &status, 0);
            return false;
        }
        std::this_thread::sleep_for(100ms);
    }
}

bool stop_preview() {
    return run_command({std::string(preview_service), "stop"}, "/dev/null", 8);
}

void start_preview() {
    run_command({std::string(preview_service), "start"}, "/var/log/camera-viewer.log", 8);
}

pid_t start_recording_process(const std::vector<std::string>& arguments) {
    return spawn_logged(std::span<const std::string>(arguments), capture_log.data());
}

bool process_exited(pid_t child) {
    int status = 0;
    return child <= 0 || ::waitpid(child, &status, WNOHANG) == child;
}

void respond_files(httplib::Response& response) {
    std::string json = R"({"files":[)";
    bool first = true;
    for (const auto& item : list_media()) {
        if (!first) json.push_back(',');
        first = false;
        json += std::format(R"({{"name":"{}","kind":"{}","bytes":{},"time":"{}"}})",
                            json_escape(item.name), item.kind, item.bytes, format_time(item.modified));
    }
    json += "]}";
    send_json(response, std::move(json));
}

std::generator<std::span<const char>> read_chunks(std::istream& input, std::uint64_t remaining) {
    std::array<char, 64 * 1024> buffer{};
    while (remaining > 0) {
        const auto requested = static_cast<std::streamsize>(
            std::min<std::uint64_t>(buffer.size(), remaining));
        input.read(buffer.data(), requested);
        const auto count = input.gcount();
        if (count <= 0) co_return;

        const auto chunk_size = static_cast<std::size_t>(count);
        remaining -= chunk_size;
        co_yield std::span<const char>{buffer.data(), chunk_size};
    }
}

void serve_file(const httplib::Request& request, httplib::Response& response) {
    const auto encoded_name = request.matches[1].str();
    const auto name = url_decode(encoded_name);
    if (!valid_name(name)) { response.status = 404; return; }
    const fs::path path = fs::path(media_dir) / name;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) { response.status = 404; return; }
    const std::string type = name.ends_with(".jpg") || name.ends_with(".jpeg") ? "image/jpeg" : "application/octet-stream";
    response.set_header("Content-Disposition", std::format("inline; filename=\"{}\"", name));
    response.set_header("Cache-Control", "private, max-age=60");
    response.set_content_provider(size, type,
        [path, size](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
            std::ifstream input(path, std::ios::binary);
            if (!input) return false;
            input.seekg(static_cast<std::streamoff>(offset));
            std::uint64_t remaining = std::min<std::uint64_t>(length, size - std::min<std::uint64_t>(offset, size));
            std::uint64_t written = 0;
            for (const auto chunk : read_chunks(input, remaining)) {
                if (!sink.write(chunk.data(), chunk.size())) return false;
                written += chunk.size();
            }
            return written == remaining;
        });
}

std::string requested_delete_name(const std::string& body) {
    const auto key = body.find(R"("name")");
    if (key == std::string::npos) return {};
    const auto colon = body.find(':', key + 6);
    if (colon == std::string::npos) return {};
    const auto opening_quote = body.find('"', colon + 1);
    if (opening_quote == std::string::npos) return {};
    const auto closing_quote = body.find('"', opening_quote + 1);
    if (closing_quote == std::string::npos) return {};
    const auto name = body.substr(opening_quote + 1, closing_quote - opening_quote - 1);
    return valid_name(name) ? name : std::string{};
}

std::string error_body_from_log(std::string message) {
    return json_error(message + "; check /var/log/camera-capture.log");
}

bool free_space_available() { return storage_info().free >= reserve_bytes; }

void create_password_file() {
    if (fs::exists(password_file) && fs::file_size(password_file) > 0) return;
    std::array<std::uint8_t, 18> random{};
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0 || ::read(fd, random.data(), random.size()) != static_cast<ssize_t>(random.size())) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("unable to generate web password");
    }
    ::close(fd);
    static constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    std::string password;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (auto byte : random) {
        buffer = (buffer << 8) | byte;
        bits += 8;
        while (bits >= 6) { bits -= 6; password.push_back(alphabet[(buffer >> bits) & 63]); }
    }
    if (bits > 0) password.push_back(alphabet[(buffer << (6 - bits)) & 63]);
    const int out = ::open(password_file.data(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (out < 0) throw std::runtime_error("unable to create web password file");
    const std::string contents = password + "\n";
    std::size_t written = 0;
    while (written < contents.size()) {
        const auto count = ::write(out, contents.data() + written, contents.size() - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            ::close(out);
            ::unlink(password_file.data());
            throw std::runtime_error("unable to write web password file");
        }
        written += static_cast<std::size_t>(count);
    }
    ::fchmod(out, 0600);
    ::close(out);
    std::println("Created web password. Read it on UART with: camera-web-password");
}

void route_get(httplib::Server& server) {
    server.Get("/", [](const auto& req, auto& res) {
        if (!require_auth(req, res)) return;
        res.set_content(page, "text/html; charset=utf-8");
        res.set_header("Cache-Control", "no-store");
    });
    server.Get("/api/status", [](const auto& req, auto& res) {
        if (!require_auth(req, res)) return;
        const auto storage = storage_info();
        const bool active = recording_is_active();
        const auto percent = storage.total ? (100 * storage.used + storage.total / 2) / storage.total : 0;
        send_json(res, std::format(R"({{"ip":"{}","recording":{},"free_bytes":{},"used_bytes":{},"used_percent":{}}})",
                                   json_escape(local_ip()), active, storage.free, storage.used, percent));
    });
    server.Get("/api/files", [](const auto& req, auto& res) {
        if (!require_auth(req, res)) return;
        respond_files(res);
    });
    server.Get(R"(/files/(.*))", [](const auto& req, auto& res) {
        if (!require_auth(req, res)) return;
        serve_file(req, res);
    });
}

void route_post(httplib::Server& server) {
    server.Post(R"(/api/.*)", [](const auto& req, auto& res) {
        if (!require_auth(req, res)) return;
        std::lock_guard camera_guard(camera_mutex);
        reap_finished_recording();
        const auto path = req.path;
        const bool active = recording_is_active();

        if (path == "/api/delete") {
            const auto name = requested_delete_name(req.body);
            if (!valid_name(name)) { send_json(res, json_error("invalid file name"), 400); return; }
            if (active && get_recording().second == (fs::path(media_dir) / name).string()) {
                send_json(res, json_error("cannot delete the active recording"), 409); return;
            }
            std::error_code ec;
            if (!fs::remove(fs::path(media_dir) / name, ec) || ec) {
                send_json(res, json_error("file not found"), 404); return;
            }
            send_json(res, std::format(R"({{"message":"Deleted {}"}})", json_escape(name)));
            return;
        }

        if (path == "/api/photo") {
            if (active) { send_json(res, json_error("stop video recording before taking a photo"), 409); return; }
            if (!free_space_available()) { send_json(res, json_error("storage is nearly full; download and delete files first"), 507); return; }
            if (!stop_preview()) { send_json(res, json_error("camera preview did not stop; check /var/log/camera-viewer.log"), 500); return; }
            const auto name = timestamp_name(".jpg");
            const auto output = (fs::path(media_dir) / name).string();
            const bool ok = run_command({"/usr/bin/rpicam-still", "--zsl", "--nopreview", "--timeout", "3000",
                "--mode", "2592:1944:10:P", "--width", "2592", "--height", "1944", "--quality", "95", "--output", output},
                capture_log.data(), 90);
            std::error_code ec;
            const auto size = fs::file_size(output, ec);
            start_preview();
            if (!ok || ec || size == 0) {
                fs::remove(output, ec);
                send_json(res, error_body_from_log("photo capture failed"), 500);
            } else {
                send_json(res, std::format(R"({{"message":"Photo saved: {}","name":"{}"}})", name, name));
            }
            return;
        }

        if (path == "/api/video/start") {
            if (active) { send_json(res, json_error("video is already recording"), 409); return; }
            if (!free_space_available()) { send_json(res, json_error("storage is nearly full; download and delete files first"), 507); return; }
            if (!stop_preview()) { send_json(res, json_error("camera preview did not stop; check /var/log/camera-viewer.log"), 500); return; }
            if (!run_command({"/sbin/modprobe", "bcm2835_codec"}, "/var/log/camera-capture.log", 10) || !fs::exists("/dev/video11")) {
                start_preview();
                send_json(res, error_body_from_log("H.264 encoder is unavailable; check bcm2835-codec and /dev/video11"), 500);
                return;
            }
            const auto name = timestamp_name(".h264");
            const auto output = (fs::path(media_dir) / name).string();
            const std::vector<std::string> args{
                "/usr/bin/rpicam-vid", "--timeout", "0", "--nopreview",
                "--mode", "1920:1080:10:P", "--width", "1920", "--height", "1080",
                "--framerate", "30", "--codec", "h264", "--inline", "--signal", "--initial", "pause",
                "--output", output
            };
            const pid_t child = start_recording_process(args);
            if (child < 0) { start_preview(); send_json(res, error_body_from_log("could not start video process"), 500); return; }
            set_recording(child, output);
            std::this_thread::sleep_for(1s);
            if (process_exited(child)) {
                set_recording(-1, {}); start_preview();
                send_json(res, error_body_from_log("video could not start"), 500); return;
            }
            std::this_thread::sleep_for(camera_warmup);
            if (process_exited(child) || ::kill(child, SIGUSR1) != 0) {
                set_recording(-1, {}); start_preview();
                send_json(res, error_body_from_log("video process stopped during camera warm-up"), 500); return;
            }
            std::this_thread::sleep_for(500ms);
            if (process_exited(child)) {
                set_recording(-1, {}); start_preview();
                send_json(res, error_body_from_log("video encoder stopped after warm-up"), 500); return;
            }
            send_json(res, R"({"message":"Recording 1080p video"})");
            return;
        }

        if (path == "/api/video/stop") {
            if (!active) { send_json(res, json_error("no video is recording"), 409); return; }
            const auto [child, output] = get_recording();
            if (child <= 0) { send_json(res, json_error("no video is recording"), 409); return; }
            ::kill(child, SIGINT);
            int status = 0;
            bool exited = false;
            const auto deadline = std::chrono::steady_clock::now() + 12s;
            while (std::chrono::steady_clock::now() < deadline) {
                const auto result = ::waitpid(child, &status, WNOHANG);
                if (result == child || (result < 0 && errno == ECHILD)) { exited = true; break; }
                std::this_thread::sleep_for(100ms);
            }
            if (!exited) {
                ::kill(child, SIGTERM);
                const auto terminate_deadline = std::chrono::steady_clock::now() + 5s;
                while (std::chrono::steady_clock::now() < terminate_deadline) {
                    const auto result = ::waitpid(child, &status, WNOHANG);
                    if (result == child || (result < 0 && errno == ECHILD)) { exited = true; break; }
                    std::this_thread::sleep_for(100ms);
                }
                if (!exited) { ::kill(child, SIGKILL); ::waitpid(child, &status, 0); }
            }
            set_recording(-1, {});
            start_preview();
            send_json(res, std::format(R"({{"message":"Video saved: {}"}})",
                                       json_escape(fs::path(output).filename().string())));
            return;
        }

        send_json(res, json_error("unknown action"), 404);
    });
}

} // namespace

int main() {
    try {
        fs::create_directories(media_dir);
        fs::create_directories("/var/log");
        create_password_file();
        httplib::Server server;
        server.set_payload_max_length(4096);
        route_get(server);
        route_post(server);
        std::println("WiFi Camera gallery listening on port 8080");
        if (!server.listen("0.0.0.0", 8080)) {
            std::println(stderr, "Could not listen on port 8080");
            return 1;
        }
    } catch (const std::exception& error) {
        std::println(stderr, "camera-web: {}", error.what());
        return 1;
    }
    return 0;
}
