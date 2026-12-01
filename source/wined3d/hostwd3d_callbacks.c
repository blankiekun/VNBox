/* Host wined3d: the parent ops wined3d calls, recorded for the guest stub (hostwd3d_callbacks.h). Compiled against
 * Wine's headers for the wined3d types. Single-threaded (CSMT off, jitJspi): no locking. */
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "objbase.h"
#include "wine/wined3d.h"
#include "hostwd3d_callbacks.h"
#include "hostwd3d_bridge.h"

struct host_parent
{
    uint32_t guest_parent;
    uint32_t guest_ops;
};

/* device and swapchain-state parents start with this header after their wined3d base */
struct owned
{
    struct owned *next;
    uint32_t owner;
};

struct host_device_parent
{
    struct wined3d_device_parent base;
    struct owned owned;
    uint32_t guest;
};

struct host_state_parent
{
    struct wined3d_swapchain_state_parent base;
    struct owned owned;
    uint32_t guest;
};

static struct owned *owned_list; /* wrappers with an owner */

C_ASSERT(offsetof(struct host_device_parent, owned) == sizeof(void *));
C_ASSERT(offsetof(struct host_state_parent, owned) == sizeof(void *));

static void owned_unlink(struct owned *o)
{
    struct owned **p;

    for (p = &owned_list; *p; p = &(*p)->next)
        if (*p == o)
        {
            *p = o->next;
            return;
        }
}

static struct owned *owned_of(void *host_wrapper)
{
    /* both wrapper types: one pointer of wined3d base (ops), then the header */
    return (struct owned *)((char *)host_wrapper + sizeof(void *));
}

void hostwd3d_owned_parent_set(void *host_wrapper, uint32_t owner)
{
    struct owned *o, *i;

    if (!host_wrapper)
        return;
    o = owned_of(host_wrapper);
    for (i = owned_list; i; i = i->next)
        if (i == o)
        {
            o->owner = owner;
            return;
        }
    o->owner = owner;
    o->next = owned_list;
    owned_list = o;
}

void hostwd3d_owned_parent_release(uint32_t owner)
{
    struct owned **p = &owned_list;

    while (*p)
    {
        struct owned *o = *p;
        if (o->owner == owner)
        {
            *p = o->next;
            free((char *)o - sizeof(void *));
        }
        else
            p = &o->next;
    }
}

/* One queue for every process that loads the stub: each record keeps the guest address space of the call that queued
 * it, and a process only counts and drains its own, so it never calls another process's guest pointers. */
struct queued
{
    struct hostwd3d_callback cb;
    const void *memory; /* wd3d_call_memory() */
};

const void *wd3d_call_memory(void); /* thunkHost.cpp */

static struct queued *queue; /* oldest first */
static uint32_t queue_count, queue_size;
static uint32_t parents_alive;

static void push(uint32_t kind, uint32_t target, uint32_t arg, uint32_t value)
{
    struct queued *q;

    if (queue_count == queue_size)
    {
        uint32_t new_size = queue_size ? queue_size * 2 : 64;
        struct queued *n = realloc(queue, new_size * sizeof(*n));
        if (!n)
            return;
        queue = n;
        queue_size = new_size;
    }
    q = &queue[queue_count++];
    q->cb.kind = kind;
    q->cb.target = target;
    q->cb.arg = arg;
    q->cb.value = value;
    q->memory = wd3d_call_memory();
}

void hostwd3d_dc_destroyed(uint32_t host_dc)
{
    push(HOSTWD3D_CB_DC_DESTROYED, 0, 0, host_dc);
}

uint32_t hostwd3d_callbacks_drain(struct hostwd3d_callback *out, uint32_t max)
{
    const void *memory = wd3d_call_memory();
    uint32_t n = 0, kept = 0, i;

    for (i = 0; i < queue_count; ++i)
    {
        if (n < max && queue[i].memory == memory)
            out[n++] = queue[i].cb;
        else
            queue[kept++] = queue[i];
    }
    queue_count = kept;
    return n;
}

uint32_t hostwd3d_callbacks_pending(void)
{
    const void *memory = wd3d_call_memory();
    uint32_t n = 0, i;

    for (i = 0; i < queue_count; ++i)
        n += queue[i].memory == memory;
    return n;
}

/* Live swapchains and the window each presents to: the last one on a window gone, the window's GL child goes too
 * (else it stays mapped over the client area, hiding the GDI drawing that follows) and the stub forgets the window. */
struct swapchain_window
{
    struct swapchain_window *next;
    uint32_t swapchain, window;
};

static struct swapchain_window *swapchain_windows;

void hostwd3d_swapchain_window_add(void *swapchain)
{
    struct wined3d_swapchain_desc desc;
    struct swapchain_window *s;

    if (!swapchain || !(s = malloc(sizeof(*s))))
        return;
    wined3d_swapchain_get_desc(swapchain, &desc);
    s->swapchain = (uint32_t)(uintptr_t)swapchain;
    s->window = (uint32_t)(uintptr_t)desc.device_window;
    s->next = swapchain_windows;
    swapchain_windows = s;
}

void hostwd3d_swapchain_window_release(uint32_t swapchain)
{
    struct swapchain_window **p, *s;
    uint32_t window = 0;

    for (p = &swapchain_windows; (s = *p); p = &s->next)
        if (s->swapchain == swapchain)
        {
            window = s->window;
            *p = s->next;
            free(s);
            break;
        }
    if (!window)
        return;
    for (s = swapchain_windows; s; s = s->next)
        if (s->window == window)
            return;
    hostWined3dUnregisterWindow(window);
    push(HOSTWD3D_CB_WINDOW_RELEASED, 0, 0, window);
}

uint32_t hostwd3d_parents_alive(void)
{
    return parents_alive;
}

static void __stdcall host_object_destroyed(void *parent)
{
    struct host_parent *p = parent;

    if (!p)
        return;
    if (p->guest_ops)
        push(HOSTWD3D_CB_OBJECT_DESTROYED, p->guest_ops, p->guest_parent, 0);
    free(p);
    --parents_alive;
}

static const struct wined3d_parent_ops host_parent_ops = { host_object_destroyed };

void *hostwd3d_parent_wrap(uint32_t guest_parent, uint32_t guest_parent_ops)
{
    struct host_parent *p = malloc(sizeof(*p));

    if (!p)
        return NULL;
    p->guest_parent = guest_parent;
    p->guest_ops = guest_parent_ops;
    ++parents_alive;
    return p;
}

const void *hostwd3d_parent_ops(void)
{
    return &host_parent_ops;
}

void hostwd3d_parent_free(void *host_parent)
{
    if (!host_parent)
        return;
    free(host_parent);
    --parents_alive;
}

uint32_t hostwd3d_parent_guest(const void *host_parent)
{
    return host_parent ? ((const struct host_parent *)host_parent)->guest_parent : 0;
}

static uint32_t guest_device_parent(struct wined3d_device_parent *device_parent)
{
    return CONTAINING_RECORD(device_parent, struct host_device_parent, base)->guest;
}

static void __cdecl host_device_created(struct wined3d_device_parent *device_parent, struct wined3d_device *device)
{
    hostwd3d_owned_parent_set(device_parent, (uint32_t)(uintptr_t)device);
    push(HOSTWD3D_CB_DEVICE_CREATED, guest_device_parent(device_parent), 0, (uint32_t)(uintptr_t)device);
}

static void __cdecl host_mode_changed(struct wined3d_device_parent *device_parent)
{
    push(HOSTWD3D_CB_MODE_CHANGED, guest_device_parent(device_parent), 0, 0);
}

static void __cdecl host_activate(struct wined3d_device_parent *device_parent, BOOL activate)
{
    push(HOSTWD3D_CB_ACTIVATE, guest_device_parent(device_parent), 0, activate ? 1 : 0);
}

/* The only parent call with a result: answered here as d3d11 answers it (no parent, null ops). */
static HRESULT __cdecl host_texture_sub_resource_created(struct wined3d_device_parent *device_parent,
        enum wined3d_resource_type type, struct wined3d_texture *texture, unsigned int sub_resource_idx,
        void **parent, const struct wined3d_parent_ops **parent_ops)
{
    *parent = NULL;
    *parent_ops = &host_parent_ops; /* host_object_destroyed(NULL) does nothing */
    push(HOSTWD3D_CB_SUB_RESOURCE_CREATED, guest_device_parent(device_parent), sub_resource_idx,
            (uint32_t)(uintptr_t)texture);
    return S_OK;
}

static const struct wined3d_device_parent_ops host_device_parent_ops =
{
    host_device_created,
    host_mode_changed,
    host_activate,
    host_texture_sub_resource_created,
};

void *hostwd3d_device_parent_wrap(uint32_t guest)
{
    struct host_device_parent *p = calloc(1, sizeof(*p));

    if (!p)
        return NULL;
    p->base.ops = &host_device_parent_ops;
    p->guest = guest;
    return &p->base;
}

void hostwd3d_device_parent_free(void *host_device_parent)
{
    if (!host_device_parent)
        return;
    owned_unlink(owned_of(host_device_parent));
    free(CONTAINING_RECORD(host_device_parent, struct host_device_parent, base));
}

static void __cdecl host_windowed_state_changed(struct wined3d_swapchain_state_parent *state_parent, BOOL windowed)
{
    push(HOSTWD3D_CB_WINDOWED_STATE_CHANGED, CONTAINING_RECORD(state_parent, struct host_state_parent, base)->guest,
            0, windowed ? 1 : 0);
}

static const struct wined3d_swapchain_state_parent_ops host_state_parent_ops = { host_windowed_state_changed };

void *hostwd3d_swapchain_state_parent_wrap(uint32_t guest)
{
    struct host_state_parent *p = calloc(1, sizeof(*p));

    if (!p)
        return NULL;
    p->base.ops = &host_state_parent_ops;
    p->guest = guest;
    return &p->base;
}

void hostwd3d_swapchain_state_parent_free(void *host_state_parent)
{
    if (!host_state_parent)
        return;
    owned_unlink(owned_of(host_state_parent));
    free(CONTAINING_RECORD(host_state_parent, struct host_state_parent, base));
}
