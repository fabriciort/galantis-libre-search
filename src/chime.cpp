// Plays the sounds of the search and of the window that asks about an AppImage.
// It is a program of its own: they do not load what the sound needs, nor wait
// for it.
//
// Without arguments, it opens the device in silence and plays when it reads a
// byte from the standard input, which the window writes with its first frame.
// With --panel, each byte is a movement of the search (chime.h), and it ends
// some time after the search closed.
// With --wake, it only keeps the device awake for a while.
//
// Without PipeWire or without a device nothing is heard, and nothing else
// happens.
#include "chime.h"
#include "core/config.h"
#include "core/platform.h"
#include "core/text.h"
#include "identity.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr double kAwake = 20.0;    // how long --wake lasts
constexpr double kLinger = 90.0;   // of --panel after the search closes, for the next opening
constexpr double kPatience = 10.0; // for a window that never appears
constexpr double kTail = 0.3;      // what is still on its way to the speakers
constexpr off_t kMaxSound = 8 << 20;
// Some monitors sleep again with a silence of only zeros. Nobody hears this.
constexpr float kAlmostNothing = 2.0f / 32768.0f;

double seconds(const timespec& time) { return double(time.tv_sec) + double(time.tv_nsec) * 1e-9; }

double now(clockid_t clock = CLOCK_MONOTONIC)
{
    timespec time{};
    clock_gettime(clock, &time);
    return seconds(time);
}

std::vector<float> load_sound(const std::string& name)
{
    namespace fs = std::filesystem;
    fs::path file = fs::path(search_core::self_executable()).parent_path() / name;
    if (std::error_code error; !fs::exists(file, error))
        file = fs::path("/usr/share") / search_core::kPackage / "sounds" / name;
    const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat info{};
    std::string bytes;
    if (fd >= 0 && ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size <= kMaxSound) {
        bytes.resize(size_t(info.st_size));
        size_t got = 0;
        for (ssize_t n = 0; got < bytes.size() && (n = ::read(fd, bytes.data() + got, bytes.size() - got)) > 0;)
            got += size_t(n);
        bytes.resize(got);
    }
    if (fd >= 0)
        ::close(fd);
    return chime::read_wav(bytes).value_or(std::vector<float>{});
}

// Held by the one that keeps the device awake. Its last change says since when
// it is, and it is empty before that.
struct Mark {
    int fd = -1;
    bool own = false;

    explicit Mark(bool wake)
    {
        const std::string path = (search_core::xdg_runtime_dir() / (std::string(search_core::kPackage) + "-chime")).string();
        fd = ::open(path.c_str(), (wake ? O_RDWR | O_CREAT : O_RDONLY) | O_CLOEXEC | O_NOFOLLOW, 0600);
        own = wake && fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0 && ::ftruncate(fd, 0) == 0;
    }
    ~Mark()
    {
        if (fd >= 0)
            ::close(fd);
    }
    Mark(const Mark&) = delete;
    Mark& operator=(const Mark&) = delete;

    void awake() const
    {
        if (own && ::pwrite(fd, "1", 1, 0) != 1)
            return;
    }
    // Since when another one keeps the device awake.
    std::optional<double> since() const
    {
        struct stat info{};
        if (fd < 0 || own || ::fstat(fd, &info) != 0 || info.st_size == 0)
            return std::nullopt;
        if (::flock(fd, LOCK_SH | LOCK_NB) == 0) { // it is not there any more
            ::flock(fd, LOCK_UN);
            return std::nullopt;
        }
        return now() - std::max(0.0, now(CLOCK_REALTIME) - seconds(info.st_mtim));
    }
};

struct Chime;

// One of the outputs of the system, and what it is doing.
struct Sink {
    Chime& of;
    pw_proxy* proxy = nullptr;
    spa_hook heard{};
    bool known = false, running = false;
};

struct Chime {
    Chime(bool wake, bool panel) : wake(wake), panel(panel), mark(wake || panel)
    {
        if (panel)
            cue.late = chime::kLateMovement;
    }

    const bool wake, panel;
    Mark mark;
    pw_main_loop* loop = nullptr;
    pw_core* link = nullptr;
    pw_stream* stream = nullptr;
    pw_registry* registry = nullptr;
    spa_source* window = nullptr;
    spa_hook news{}, core{};
    int rounds = 0;
    std::map<uint32_t, std::unique_ptr<Sink>> sinks;
    std::map<char, std::vector<float>> sounds; // the one of the window has no letter
    char next = 0;                             // the one that was asked for
    chime::Cue cue;
    chime::Mixer mixer;
    bool playing = false;
    std::pair<char, double> latest{0, -1}; // of the panel
    std::optional<double> closed;
    uint32_t noise = 1;
    const double began = now();
    double last = 0; // when the last sample was given

    void quit() { pw_main_loop_quit(loop); }

    // An output that was running before belongs to a sound that is being heard,
    // or to the one that keeps it awake, which knows since when.
    void woke(bool before)
    {
        const double since = before ? mark.since().value_or(began - chime::kWakeUp) : now();
        cue.awake = std::max(cue.awake.value_or(since), since);
        mark.awake();
    }
};

void told(void* data, const pw_node_info* info)
{
    auto& sink = *static_cast<Sink*>(data);
    const bool running = info->state == PW_NODE_STATE_RUNNING;
    if (running && !sink.running)
        sink.of.woke(!sink.known);
    sink.known = true;
    sink.running = running;
}

const pw_node_events kNode = [] {
    pw_node_events events{};
    events.version = PW_VERSION_NODE_EVENTS;
    events.info = told;
    return events;
}();

void forget(Sink& sink)
{
    spa_hook_remove(&sink.heard);
    pw_proxy_destroy(sink.proxy);
}

void came(void* data, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* about)
{
    auto& self = *static_cast<Chime*>(data);
    const char* const kind = about ? spa_dict_lookup(about, PW_KEY_MEDIA_CLASS) : nullptr;
    if (!kind || std::string_view(type) != PW_TYPE_INTERFACE_Node || std::string_view(kind) != "Audio/Sink")
        return;
    auto sink = std::make_unique<Sink>(Sink{self});
    sink->proxy = static_cast<pw_proxy*>(pw_registry_bind(self.registry, id, type, PW_VERSION_NODE, 0));
    if (!sink->proxy)
        return;
    pw_node_add_listener(reinterpret_cast<pw_node*>(sink->proxy), &sink->heard, &kNode, sink.get());
    self.sinks[id] = std::move(sink);
}

void went(void* data, uint32_t id)
{
    auto& self = *static_cast<Chime*>(data);
    if (const auto at = self.sinks.find(id); at != self.sinks.end()) {
        forget(*at->second);
        self.sinks.erase(at);
    }
}

const pw_registry_events kNews = [] {
    pw_registry_events events{};
    events.version = PW_VERSION_REGISTRY_EVENTS;
    events.global = came;
    events.global_remove = went;
    return events;
}();

void wanted(void* data)
{
    auto& self = *static_cast<Chime*>(data);
    pw_buffer* const buffer = pw_stream_dequeue_buffer(self.stream);
    if (!buffer)
        return;
    spa_data& to = buffer->buffer->datas[0];
    if (to.data) {
        constexpr uint32_t kFrame = 2 * sizeof(float);
        uint64_t frames = to.maxsize / kFrame;
        if (buffer->requested)
            frames = std::min(frames, buffer->requested);
        auto* out = static_cast<float*>(to.data);
        const auto step = self.cue.at(now());
        if (step == chime::Cue::Step::Begin) {
            self.playing = true;
            self.mixer.play(self.sounds[self.next]);
        }
        if (step != chime::Cue::Step::Wait && (step == chime::Cue::Step::Begin || self.panel))
            self.cue.asked.reset();
        const bool silent = self.mixer.isIdle();
        for (uint64_t i = 0; i < 2 * frames; ++i) {
            out[i] = 0;
            if (silent) {
                self.noise = self.noise * 1664525u + 1013904223u;
                out[i] = self.noise >> 31 ? kAlmostNothing : -kAlmostNothing;
            }
        }
        self.mixer.mix(out, frames);
        if (self.playing && self.mixer.isIdle() && self.last == 0)
            self.last = now();
        to.chunk->offset = 0;
        to.chunk->stride = kFrame;
        to.chunk->size = uint32_t(frames * kFrame);
    }
    pw_stream_queue_buffer(self.stream, buffer);
}

void changed(void* data, pw_stream_state, pw_stream_state state, const char*)
{
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED)
        static_cast<Chime*>(data)->quit();
}

const pw_stream_events kStream = [] {
    pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.state_changed = changed;
    events.process = wanted;
    return events;
}();

void looked(void* data, uint64_t)
{
    auto& self = *static_cast<Chime*>(data);
    const double time = now();
    const bool over = self.panel ? self.closed && time - *self.closed > kLinger
        : self.wake ? time - self.began > kAwake
        : self.playing ? self.last > 0 && time - self.last > kTail
        : self.cue.asked ? self.cue.at(time) == chime::Cue::Step::GiveUp
                         : time - self.began > kPatience;
    if (over)
        self.quit();
}

void connect(Chime& self)
{
    uint8_t room[1024];
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(room, sizeof(room));
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.rate = chime::kRate;
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod* format = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
    if (pw_stream_connect(self.stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                          static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), &format, 1) < 0)
        self.quit();
}

// First what the outputs are doing, asked in two rounds, and then ours: it
// would wake one of them before it was known to be asleep.
void answered(void* data, uint32_t id, int)
{
    auto& self = *static_cast<Chime*>(data);
    if (id != PW_ID_CORE || self.rounds >= 2)
        return;
    if (++self.rounds == 1)
        pw_core_sync(self.link, PW_ID_CORE, 0);
    else
        connect(self);
}

void failed(void* data, uint32_t id, int, int, const char*)
{
    if (id == PW_ID_CORE) // PipeWire went away
        static_cast<Chime*>(data)->quit();
}

const pw_core_events kCore = [] {
    pw_core_events events{};
    events.version = PW_VERSION_CORE_EVENTS;
    events.done = answered;
    events.error = failed;
    return events;
}();

// The window is on the screen, or it went away before that.
void called(void* data, int fd, uint32_t)
{
    auto& self = *static_cast<Chime*>(data);
    char byte = 0;
    const ssize_t got = ::read(fd, &byte, 1);
    if (self.panel) {
        if (got <= 0)
            self.quit();
        else if (byte == chime::kOpened)
            self.closed.reset();
        else if (byte == chime::kClosed)
            self.closed = now();
        else if (self.sounds.contains(byte) && (self.latest.first != byte || now() - self.latest.second >= chime::kApart)) {
            self.latest = {byte, now()};
            self.next = byte;
            self.cue.asked = self.latest.second;
        }
        return;
    }
    if (got == 1 && !self.cue.asked && !self.playing)
        self.cue.asked = now();
    if (got <= 0) {
        if (!self.cue.asked && !self.playing)
            self.quit();
        pw_loop_destroy_source(pw_main_loop_get_loop(self.loop), std::exchange(self.window, nullptr));
    }
}

} // namespace

int main(int argc, char** argv)
{
    const bool wake = argc > 1 && std::string_view(argv[1]) == "--wake";
    const bool panel = argc > 1 && std::string_view(argv[1]) == "--panel";
    if (argc > 1 && !wake && !panel) {
        std::fputs("Search starts this program by itself.\n", stderr);
        return 2;
    }
    Chime self(wake, panel);
    if (wake && !self.mark.own)
        return 0; // another one does it
    const std::map<char, const char*> files = wake ? std::map<char, const char*>{}
        : panel ? std::map<char, const char*>{{chime::kExpand, "expand.wav"}, {chime::kCollapse, "collapse.wav"}, {chime::kSwitch, "switch.wav"}}
                : std::map<char, const char*>{{0, "appimage.wav"}};
    for (const auto& [name, file] : files) {
        self.sounds[name] = load_sound(file);
        if (self.sounds[name].empty())
            return 1;
    }
    pw_init(&argc, &argv);
    self.loop = pw_main_loop_new(nullptr);
    if (!self.loop)
        return 1;
    pw_loop* const loop = pw_main_loop_get_loop(self.loop);
    pw_context* const context = pw_context_new(loop, nullptr, 0);
    self.link = context ? pw_context_connect(context, nullptr, 0) : nullptr;
    if (!self.link)
        return 1;
    self.stream = pw_stream_new(
        self.link, search_core::kProductName,
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Notification",
                          PW_KEY_APP_NAME, search_core::kProductName, PW_KEY_NODE_NAME, search_core::kPackage,
                          PW_KEY_NODE_DESCRIPTION, search_core::kProductName, PW_KEY_NODE_LATENCY, "512/48000", nullptr));
    self.registry = pw_core_get_registry(self.link, PW_VERSION_REGISTRY, 0);
    if (!self.stream || !self.registry)
        return 1;
    spa_hook stream{};
    pw_stream_add_listener(self.stream, &stream, &kStream, &self);
    pw_core_add_listener(self.link, &self.core, &kCore, &self);
    pw_registry_add_listener(self.registry, &self.news, &kNews, &self);
    pw_core_sync(self.link, PW_ID_CORE, 0);
    if (!wake)
        self.window = pw_loop_add_io(loop, STDIN_FILENO, SPA_IO_IN | SPA_IO_HUP, false, called, &self);
    spa_source* const timer = pw_loop_add_timer(loop, looked, &self);
    timespec every{0, 20'000'000};
    pw_loop_update_timer(loop, timer, &every, &every, false);
    pw_main_loop_run(self.loop);
    // What is open ends with the program.
    return 0;
}
