#include "hle/nvn/shader_dump.h"

#include <unistd.h>

#include <ctime>
#include <cerrno>
#include "hle/nvn/shader/translator.h"
#include <mutex>
#include <unordered_set>
#include <vector>

#include "common/log.h"
#include "common/platform.h"
#include "runtime/runtime.h"

namespace dsr::hle::nvn {
namespace {
constexpr const char* kTag = "shader";
std::mutex g_mutex;
std::unordered_set<uint64_t> g_seen;
int g_fd = -2;  // -2: not opened yet, -1: unavailable
uint32_t g_count = 0;
size_t g_bytes = 0;

uint64_t Fnv1a(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

bool WriteAll(int fd, const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    while (n) {
        ssize_t w = write(fd, b, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        b += w;
        n -= size_t(w);
    }
    return true;
}
}  // namespace

void DumpShader(uint64_t code_address, const void* code, size_t code_size, const void* control, size_t control_size) {
    if (!code || !code_size) return;
    // Only with Detailed diagnostic files on (settings menu; detailed_logs): a dump per start adds up on the phone.
    if (!dsr::GetRuntime().config.detailed_logs) return;
    uint64_t key = Fnv1a(code, code_size);
    if (control) key = Fnv1a(control, control_size, key);
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_seen.insert(key).second) return;
    if (g_fd == -2) {
        time_t now = time(nullptr);
        tm t;
        localtime_r(&now, &t);
        char name[64];
        strftime(name, sizeof(name), "dsr_shaders_%Y%m%d_%H%M%S.bin", &t);
        g_fd = dsr::platform::CreateUserFile(name, "application/octet-stream");
        if (g_fd >= 0)
            LOGI(kTag, "dumping shaders to Download/DSRNative/logs/%s", name);
        else
            LOGW(kTag, "could not create the shader dump file");
    }
    const uint32_t index = g_count++;
    if (index < 8 || index % 100 == 0)
        LOGI(kTag, "shader %u: %zu bytes of code, %zu bytes of control data", index, code_size, control_size);
    if (g_fd < 0) return;
    struct Header {
        char magic[4];
        uint32_t version, index, code_size, control_size, reserved;
        uint64_t address;
    } h{{'D', 'S', 'H', 'D'}, 1, index, uint32_t(code_size), uint32_t(control ? control_size : 0), 0, code_address};
    bool ok = WriteAll(g_fd, &h, sizeof(h)) && WriteAll(g_fd, code, code_size) &&
              (!control || WriteAll(g_fd, control, control_size));
    g_bytes += sizeof(h) + code_size + (control ? control_size : 0);
    if (!ok) {
        LOGW(kTag, "shader dump write failed; stopping the dump");
        close(g_fd);
        g_fd = -1;
    }
}

void DumpTranslatedShader(uint64_t hash, uint64_t variant, const shader::TranslateOptions& opt,
                          const shader::TranslateResult& r) {
    if (!dsr::GetRuntime().config.detailed_logs) return;
    // Independent of the opaque driver pipeline cache. All integers are little-endian on Android.
    // One stream per process; close on error or size limit. No calls in the cached shader hot path.
    struct Stream {
        int fd = -2;
        size_t bytes = 0;
        ~Stream() { if (fd >= 0) close(fd); }
    };
    static Stream stream;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (stream.fd == -1) return;
    constexpr size_t kMaxBytes = 256ull * 1024 * 1024;
    constexpr uint32_t kHeaderWords = 82;
    if (r.spirv.size() > kMaxBytes / 4 || r.error.size() > 65536) return;
    const size_t bytes = kHeaderWords * 4 + r.spirv.size() * 4 + r.error.size();
    if (bytes > kMaxBytes - stream.bytes) {
        LOGW(kTag, "translated shader export reached 256 MiB limit");
        if (stream.fd >= 0) close(stream.fd);
        stream.fd = -1;
        return;
    }
    if (stream.fd == -2) {
        time_t now = time(nullptr);
        tm t{};
        localtime_r(&now, &t);
        char name[80];
        strftime(name, sizeof(name), "dsr_spirv_%Y%m%d_%H%M%S.bin", &t);
        stream.fd = dsr::platform::CreateUserFile(name, "application/octet-stream");
        if (stream.fd < 0) {
            stream.fd = -1;
            LOGW(kTag, "could not create translated shader export");
            return;
        }
        LOGI(kTag, "translated shaders -> Download/DSRNative/logs/%s", name);
    }
    const auto& i = r.info;
    const uint32_t flags = uint32_t(i.writes_depth) | (uint32_t(i.uses_discard) << 1) |
                           (uint32_t(i.writes_point_size) << 2) | (uint32_t(i.uses_primitive_id) << 3);
    const uint32_t options = uint32_t(opt.gl_depth_range) | (uint32_t(opt.alpha_func) << 4) |
                             (uint32_t(opt.debug_outputs) << 8) | (uint32_t(opt.depth_test_func) << 12);
    uint32_t hd[kHeaderWords] = {
        0x31565344u, 1, kHeaderWords, uint32_t(hash), uint32_t(hash >> 32),
        uint32_t(variant), uint32_t(variant >> 32), r.ok ? uint32_t(i.stage) : UINT32_MAX,
        uint32_t(r.ok), uint32_t(r.spirv.size()), uint32_t(r.error.size()),
        i.cbuf_mask, i.texture_mask, i.shadow_mask, i.image_mask, i.input_mask, i.flat_mask,
        i.output_mask, flags, i.instruction_count, opt.int_attrib_mask, opt.signed_attrib_mask, options, opt.debug_slot
    };
    for (unsigned n = 0; n < 18; ++n) hd[24 + n] = i.cbuf_bytes[n];
    for (unsigned n = 0; n < 32; ++n) hd[42 + n] = uint32_t(i.texture_dim[n]) | (uint32_t(i.texture_array[n]) << 8);
    for (unsigned n = 0; n < 8; ++n) hd[74 + n] = uint32_t(i.image_dim[n]) | (uint32_t(i.image_array[n]) << 8);
    if (!WriteAll(stream.fd, hd, sizeof(hd)) ||
        !WriteAll(stream.fd, r.spirv.data(), r.spirv.size() * 4) ||
        !WriteAll(stream.fd, r.error.data(), r.error.size())) {
        LOGW(kTag, "translated shader export write failed; stopping capture");
        close(stream.fd);
        stream.fd = -1;
        return;
    }
    stream.bytes += bytes;
}

}  // namespace dsr::hle::nvn
