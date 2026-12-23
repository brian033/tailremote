/*
 * Prompt-free GNOME sessions for hosts whose RemoteDesktop portal cannot remember permission
 * (portal version 1, e.g. Ubuntu 22.04). Talks to the Mutter API that backs the portal.
 * Opt-in only: see `tailremote unattended`.
 */
#include "tr_portal_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* RemoteDesktop portal version that introduced persist_mode / restore_token. */
#define TR_PORTAL_RD_VERSION_PERSIST 2u

tr_unattended_support_t tr_portal_eval_unattended(bool has_mutter, bool has_portal,
                                                  uint32_t portal_version) {
    if (has_portal && portal_version >= TR_PORTAL_RD_VERSION_PERSIST) {
        return TR_UNATTENDED_NOT_NEEDED;
    }
    return (has_mutter && has_portal) ? TR_UNATTENDED_SUPPORTED : TR_UNATTENDED_UNSUPPORTED;
}

#ifdef TAILREMOTE_HAS_SDBUS

#define MUTTER_SC_DEST         "org.gnome.Mutter.ScreenCast"
#define MUTTER_SC_PATH         "/org/gnome/Mutter/ScreenCast"
#define MUTTER_SC_SESSION      "org.gnome.Mutter.ScreenCast.Session"
#define MUTTER_SC_STREAM       "org.gnome.Mutter.ScreenCast.Stream"
#define MUTTER_CURSOR_METADATA 2u
#define MUTTER_TIMEOUT_US      5000000ULL

static uint64_t mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

tr_unattended_support_t tr_portal_mutter_support(sd_bus *bus) {
    int32_t mutter_version = 0;
    uint32_t portal_version = 0;
    bool has_mutter = sd_bus_get_property_trivial(bus, TR_MUTTER_RD_DEST, TR_MUTTER_RD_PATH,
                                                  TR_MUTTER_RD_DEST, "Version", NULL, 'i',
                                                  &mutter_version) >= 0;
    bool has_portal = sd_bus_get_property_trivial(bus, TR_PORTAL_DEST, TR_PORTAL_PATH,
                                                  TR_PORTAL_IFACE_RD, "version", NULL, 'u',
                                                  &portal_version) >= 0;
    return tr_portal_eval_unattended(has_mutter, has_portal, portal_version);
}

/* Sends call (consuming it) and copies the returned object path. */
static bool call_for_path(sd_bus *bus, sd_bus_message *call, char *out, size_t cap) {
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *path = NULL;
    int r = sd_bus_call(bus, call, MUTTER_TIMEOUT_US, &err, &reply);
    if (r >= 0) r = sd_bus_message_read(reply, "o", &path);
    bool ok = r > 0 && path && strlen(path) < cap;
    if (ok) {
        snprintf(out, cap, "%s", path);
    } else {
        fprintf(stderr, "[unattended] %s failed: %s\n", sd_bus_message_get_member(call),
                err.message ? err.message : strerror(r < 0 ? -r : EPROTO));
    }
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    return ok;
}

static bool create_remote_desktop(sd_bus *bus, char *out, size_t cap) {
    sd_bus_message *m = NULL;
    if (sd_bus_message_new_method_call(bus, &m, TR_MUTTER_RD_DEST, TR_MUTTER_RD_PATH,
                                       TR_MUTTER_RD_DEST, "CreateSession") < 0) {
        return false;
    }
    return call_for_path(bus, m, out, cap);
}

static bool create_screen_cast(sd_bus *bus, const char *rd_session, char *out, size_t cap) {
    char *id = NULL;
    if (sd_bus_get_property_string(bus, TR_MUTTER_RD_DEST, rd_session, TR_MUTTER_RD_SESSION,
                                   "SessionId", NULL, &id) < 0) {
        return false;
    }
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(bus, &m, MUTTER_SC_DEST, MUTTER_SC_PATH,
                                           MUTTER_SC_DEST, "CreateSession");
    if (r >= 0) {
        r = sd_bus_message_append(m, "a{sv}", 1, "remote-desktop-session-id", "s", id);
    }
    free(id);
    if (r < 0) {
        sd_bus_message_unref(m);
        return false;
    }
    return call_for_path(bus, m, out, cap);
}

/* An empty connector selects the primary monitor. */
static bool record_monitor(sd_bus *bus, const char *sc_session, const char *connector,
                           char *out, size_t cap) {
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(bus, &m, MUTTER_SC_DEST, sc_session,
                                           MUTTER_SC_SESSION, "RecordMonitor");
    if (r >= 0) {
        r = sd_bus_message_append(m, "sa{sv}", connector, 1,
                                  "cursor-mode", "u", MUTTER_CURSOR_METADATA);
    }
    if (r < 0) {
        sd_bus_message_unref(m);
        return false;
    }
    return call_for_path(bus, m, out, cap);
}

static int on_stream_added(sd_bus_message *m, void *userdata, sd_bus_error *ret_err) {
    (void)ret_err;
    (void)sd_bus_message_read(m, "u", (uint32_t *)userdata);
    return 0;
}

static void read_stream_geometry(sd_bus *bus, tr_mutter_stream_t *out) {
    sd_bus_message *m = NULL;
    if (sd_bus_get_property(bus, MUTTER_SC_DEST, out->stream, MUTTER_SC_STREAM,
                            "Parameters", NULL, &m, "a{sv}") < 0) {
        return;
    }
    if (sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char *key = NULL;
            int32_t a = 0, b = 0;
            if (sd_bus_message_read(m, "s", &key) <= 0) break;
            bool pos = strcmp(key, "position") == 0;
            if (pos || strcmp(key, "size") == 0) {
                if (sd_bus_message_read(m, "v", "(ii)", &a, &b) < 0) break;
                if (pos) {
                    out->has_pos = true;
                    out->x = a;
                    out->y = b;
                } else if (a > 0 && b > 0) {
                    out->width = (uint32_t)a;
                    out->height = (uint32_t)b;
                }
            } else if (sd_bus_message_skip(m, "v") < 0) {
                break;
            }
            if (sd_bus_message_exit_container(m) < 0) break;
        }
    }
    sd_bus_message_unref(m);
}

static bool start_and_wait_for_node(sd_bus *bus, tr_mutter_stream_t *out) {
    sd_bus_slot *slot = NULL;
    if (sd_bus_match_signal(bus, &slot, MUTTER_SC_DEST, out->stream, MUTTER_SC_STREAM,
                            "PipeWireStreamAdded", on_stream_added, &out->node_id) < 0) {
        return false;
    }
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, TR_MUTTER_RD_DEST, out->session, TR_MUTTER_RD_SESSION,
                               "Start", &err, NULL, "");
    if (r < 0) {
        fprintf(stderr, "[unattended] Start failed: %s\n",
                err.message ? err.message : strerror(-r));
    }
    sd_bus_error_free(&err);

    uint64_t deadline = mono_us() + MUTTER_TIMEOUT_US;
    while (r >= 0 && out->node_id == 0u) {
        r = sd_bus_process(bus, NULL);
        if (r != 0) continue;
        uint64_t now = mono_us();
        if (now >= deadline) break;
        r = sd_bus_wait(bus, deadline - now);
        if (r == -EINTR) r = 0;
    }
    sd_bus_slot_unref(slot);
    return out->node_id != 0u;
}

bool tr_portal_mutter_open(sd_bus *bus, const char *display_id, tr_mutter_stream_t *out) {
    memset(out, 0, sizeof(*out));
    char sc_session[256];
    if (!create_remote_desktop(bus, out->session, sizeof(out->session))) {
        /* GNOME refuses new sessions while the screen is locked. */
        return false;
    }
    if (create_screen_cast(bus, out->session, sc_session, sizeof(sc_session)) &&
        record_monitor(bus, sc_session, display_id ? display_id : "",
                       out->stream, sizeof(out->stream)) &&
        start_and_wait_for_node(bus, out)) {
        read_stream_geometry(bus, out);
        return true;
    }
    tr_portal_mutter_stop(bus, out->session);
    return false;
}

void tr_portal_mutter_stop(sd_bus *bus, const char *session) {
    (void)sd_bus_call_method(bus, TR_MUTTER_RD_DEST, session, TR_MUTTER_RD_SESSION,
                             "Stop", NULL, NULL, "");
}

tr_unattended_support_t tr_portal_detect_unattended(void) {
    sd_bus *bus = NULL;
    if (sd_bus_open_user(&bus) < 0 || !bus) return TR_UNATTENDED_UNSUPPORTED;
    tr_unattended_support_t support = tr_portal_mutter_support(bus);
    sd_bus_flush_close_unref(bus);
    return support;
}

#else

tr_unattended_support_t tr_portal_detect_unattended(void) { return TR_UNATTENDED_UNSUPPORTED; }

#endif /* TAILREMOTE_HAS_SDBUS */
