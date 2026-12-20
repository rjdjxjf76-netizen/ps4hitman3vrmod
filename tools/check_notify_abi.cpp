// Compiled only in CI, against the real OpenOrbis headers (syntax only, never linked or run). It fails the build if
// the notification request struct in src/orbis/notify.cpp does not match the toolchain's own declaration.
#include <orbis/libkernel.h>

#include <cstddef>

static_assert(NotificationRequest == 0, "type value the GoldHEN NotifyStatic uses");
static_assert(sizeof(OrbisNotificationRequest) == 3120);
static_assert(offsetof(OrbisNotificationRequest, type) == 0);
static_assert(offsetof(OrbisNotificationRequest, targetId) == 16);
static_assert(offsetof(OrbisNotificationRequest, unk3) == 40);
static_assert(offsetof(OrbisNotificationRequest, useIconImageUri) == 44);
static_assert(offsetof(OrbisNotificationRequest, message) == 45);
static_assert(offsetof(OrbisNotificationRequest, iconUri) == 1069);
static_assert(sizeof(OrbisNotificationRequest::message) == 1024);
static_assert(sizeof(OrbisNotificationRequest::iconUri) == 1024);
