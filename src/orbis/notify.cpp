// On-screen notification through sceKernelSendNotificationRequest, exactly as GoldHEN's plugin_common.c NotifyStatic
// does it (common/plugin_common.c in the GoldHEN plugin repository): type 0, unk3 0, useIconImageUri 1, targetId -1,
// message and iconUri strings.
//
// The request struct is declared here under my own name instead of using the toolchain's, so this file does not
// depend on which headers a given OpenOrbis build ships. Its layout is the one the PS4 homebrew notification code
// uses; the CI log prints the toolchain's own declaration so the two can be compared (see build.yml).

#include "notify.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

struct NotifyRequest {
    std::int32_t type;
    std::int32_t reqId;
    std::int32_t priority;
    std::int32_t msgId;
    std::int32_t targetId;
    std::int32_t userId;
    std::int32_t unk1;
    std::int32_t unk2;
    std::int32_t appId;
    std::int32_t errorNum;
    std::int32_t unk3;
    std::uint8_t useIconImageUri;
    char message[1024];
    char iconUri[1024];
    char unk[1024];
};

static_assert(offsetof(NotifyRequest, useIconImageUri) == 44);
static_assert(offsetof(NotifyRequest, message) == 45);
static_assert(offsetof(NotifyRequest, iconUri) == 1069);
static_assert(sizeof(NotifyRequest) == 3120);  // 3117 bytes of fields, padded to the 4-byte alignment

// The symbol is libkernel's; the C++ name is mine so that a toolchain header that also declares it cannot clash.
extern "C" std::int32_t HmSendNotificationRequest(std::int32_t device, void* request, std::size_t size,
                                                  std::int32_t blocking) __asm__("sceKernelSendNotificationRequest");

constexpr const char* kIcon = "cxml://psnotification/tex_icon_system";

std::atomic<bool> g_enabled{true};

}  // namespace

namespace hm::orbis {

void SetNotificationsEnabled(bool enabled) { g_enabled.store(enabled, std::memory_order_relaxed); }

void Notify(const char* text) {
    if (text == nullptr || !g_enabled.load(std::memory_order_relaxed)) return;
    NotifyRequest request;
    std::memset(&request, 0, sizeof(request));
    request.targetId = -1;
    request.useIconImageUri = 1;
    std::snprintf(request.message, 201, "%s", text);
    std::snprintf(request.iconUri, sizeof(request.iconUri), "%s", kIcon);
    (void)HmSendNotificationRequest(0, &request, sizeof(request), 0);
}

}  // namespace hm::orbis
