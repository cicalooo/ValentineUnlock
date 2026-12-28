/* Runs the real renderer on a PC against a small imitation of the console's
 * Mono and widget library. It only knows what is proven to work on a PS5 (the
 * renderer's own log on firmware 12.70): RemoveChild does nothing there, and a
 * Panel can't be given a background.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define PICTURE_DIRS "build"
#define static_assert(...) /* the console's socket constants */
#include "../overlay/renderer/renderer.cpp"
#undef static_assert

extern "C" {
#include "vu.h"
}

#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); std::exit(1); } } while (0)

namespace common_fps::ps5::shellui {
void record_stage(const char*) noexcept {}
namespace {

struct MonoClass { std::string name; };
struct MonoString { std::string s; };
struct MonoMethod { std::string name; };
struct MonoProperty { std::string name; };
struct MonoObject {
    std::string cls, name, text;
    std::map<std::string, float> v;
    MonoObject* parent{};
    std::vector<MonoObject*> children;
    float value[4]{};
};
std::vector<MonoObject*> g_handles{nullptr};
MonoObject* g_scene;
bool g_can_remove = true, g_can_create = true, g_can_load = true;
float g_root_w = 1920, g_root_h = 1080;
int g_live_handles;

MonoObject* object(const char* cls) {
    auto* o = new MonoObject;
    o->cls = cls;
    return o;
}
void new_scene() {
    g_scene = object("Scene");
    g_scene->children.push_back(object("Root"));
}
MonoObject* root() { return g_scene->children[0]; }

/* one setter per property: compiled code gets the value in a register */
const char* const kFloats[] = {"X", "Y", "Width", "Height"};
const char* const kInts[] = {"HorizontalAlignment", "VerticalAlignment", "Visible",
                             "FitWidthToText", "FitHeightToText"};
template <int N> void set_f(MonoObject* o, float v) { o->v[kFloats[N]] = v; }
template <int N> void set_i(MonoObject* o, int v) { o->v[kInts[N]] = static_cast<float>(v & 0xff); }
void set_name(MonoObject* o, MonoString* s) { o->name = s->s; }
void set_text(MonoObject* o, MonoString* s) { o->text = s->s; }
void font(void* o, int size, int, int weight) { static_cast<float*>(o)[0] = size; static_cast<float*>(o)[1] = weight; }
void color(void* o, float r, float g, float b, float a) { float c[4] = {r, g, b, a}; std::memcpy(o, c, sizeof(c)); }

extern "C" {
MonoDomain* mono_get_root_domain() { return reinterpret_cast<MonoDomain*>(1); }
MonoDomain* mono_domain_get() { return mono_get_root_domain(); }
MonoThread* mono_thread_attach(MonoDomain*) { return nullptr; }
MonoAssembly* mono_domain_assembly_open(MonoDomain*, const char*) { return nullptr; }
MonoImage* mono_assembly_get_image(MonoAssembly*) { return nullptr; }
MonoClass* mono_class_from_name(MonoImage*, const char*, const char* n) { return new MonoClass{n}; }
MonoMethod* mono_class_get_method_from_name(MonoClass* k, const char* n, int) {
    if (!std::strcmp(n, "RemoveChild") || (!std::strcmp(n, "RemoveFromParent") && !g_can_remove) ||
        (!std::strcmp(n, "LoadAsync") && !g_can_load))
        return nullptr;
    return new MonoMethod{!std::strcmp(n, ".ctor") ? k->name : n};
}
MonoProperty* mono_class_get_property_from_name(MonoClass*, const char* n) {
    return std::strncmp(n, "Background", 10) ? new MonoProperty{n} : nullptr;
}
MonoMethod* mono_property_get_get_method(MonoProperty* p) { return new MonoMethod{"get_" + p->name}; }
MonoMethod* mono_property_get_set_method(MonoProperty* p) { return new MonoMethod{"set_" + p->name}; }
MonoString* mono_string_new(MonoDomain*, const char* s) { return new MonoString{s}; }
MonoObject* mono_object_new(MonoDomain*, MonoClass* k) { return g_can_create || k->name != "Label" ? object(k->name.c_str()) : nullptr; }
void mono_runtime_object_init(MonoObject*) {}
void* mono_object_unbox(MonoObject* o) { return o->value; }
void* mono_compile_method(MonoMethod* m) {
    static void* const f[] = {(void*)set_f<0>, (void*)set_f<1>, (void*)set_f<2>, (void*)set_f<3>};
    static void* const i[] = {(void*)set_i<0>, (void*)set_i<1>, (void*)set_i<2>, (void*)set_i<3>, (void*)set_i<4>};
    if (m->name == "UIFont") return (void*)font;
    if (m->name == "UIColor") return (void*)color;
    if (m->name == "set_Name") return (void*)set_name;
    if (m->name == "set_Text") return (void*)set_text;
    for (int k = 0; k < 4; ++k) if (m->name == std::string("set_") + kFloats[k]) return f[k];
    for (int k = 0; k < 5; ++k) if (m->name == std::string("set_") + kInts[k]) return i[k];
    return nullptr;
}
std::uint32_t mono_gchandle_new(MonoObject* o, int) { ++g_live_handles; g_handles.push_back(o); return g_handles.size() - 1; }
MonoObject* mono_gchandle_get_target(std::uint32_t h) { return g_handles.at(h); }
void mono_gchandle_free(std::uint32_t h) { CHECK(g_handles.at(h)); --g_live_handles; g_handles[h] = nullptr; }
MonoObject* mono_runtime_invoke(MonoMethod* m, void* self, void** args, MonoObject**) {
    auto* o = static_cast<MonoObject*>(self);
    if (m->name == "FindContainerSceneByPath") return g_scene;
    if (m->name == "get_RootWidget") return o->children[0];
    if (m->name == "AppendChild") {
        auto* c = static_cast<MonoObject*>(args[0]);
        c->parent = o;
        o->children.push_back(c);
    } else if (m->name == "RemoveFromParent") {
        auto& c = o->parent->children;
        c.erase(std::remove(c.begin(), c.end(), o), c.end());
        o->parent = nullptr;
    } else if (m->name == "set_Font") {
        std::memcpy(&o->v["size"], args[0], sizeof(float));
    } else if (m->name == "set_TextColor") {
        std::memcpy(o->value, args[0], sizeof(o->value));
    } else if (m->name == "get_Width" || m->name == "get_Height") {
        const bool w = m->name == "get_Width";
        auto* box = object("box");
        if (o->cls == "Root") box->value[0] = w ? g_root_w : g_root_h;
        else if (o->cls == "Label") box->value[0] = o->v["size"] * (w ? 0.6f * o->text.size() : 1.33f);
        else box->value[0] = o->v[w ? "Width" : "Height"];
        return box;
    }
    return nullptr;
}
int scePadOpen(int, int, int, const void*) { return -1; }
int scePadClose(int) { return 0; }
int scePadGetHandle(int, int, int) { return -1; }
int scePadReadState(int, void*) { return -1; }
int sceUserServiceGetForegroundUser(int*) { return -1; }
}

void frames(int n) { while (n--) draw_cards(); }
void show(const vu_screen& s) { g_screen = s; g_screen_ms = now_ms(); }

vu_screen screen(bool menu, bool stats, int row = 0) {
    struct menu m{};
    struct settings s;
    struct status st{};
    struct stats v = {60, 58, 167, 54, 65, 70, 2230, 40, 192, 13400, {}};
    vu_screen o;
    settings_default(&s);
    m.open = menu;
    m.row = row;
    st.fps = 60;
    st.w = 1920;
    st.h = 2160;
    for (int i = 0; i < VU_BARS; ++i)
        v.bar[i] = i == 20 ? VU_BAR_MAX : 83;
    menu_render(&m, &s, &st, stats ? &v : nullptr, &o);
    return o;
}

const MonoObject* named(const std::string& n) {
    for (const MonoObject* c : root()->children)
        if (c->name == n)
            return c;
    return nullptr;
}
bool near(float a, float b) { return std::fabs(a - b) < 0.6f; }

/* everything on screen lies inside its card */
void check_inside(float left, float top, float w, float h) {
    for (MonoObject* c : root()->children) {
        const bool label = c->cls == "Label";
        const float x = c->v["X"], y = c->v["Y"],
                    cw = label ? c->v["size"] * 0.6f * c->text.size() : c->v["Width"],
                    ch = label ? c->v["size"] * 1.33f : c->v["Height"], edge = c->cls == "ImageBox" ? 13 : 0;
        CHECK(x >= left - edge && y >= top - edge);
        if (!label || c->text.size() < 40) /* the fake font is wider than the real one */
            CHECK(x + cw <= left + w + edge && y + ch <= top + h + edge);
    }
}

void test() {
    g_pui_image = reinterpret_cast<MonoImage*>(1);
    g_domain = mono_get_root_domain();
    g_find_scene_method = new MonoMethod{"FindContainerSceneByPath"};
    g_menu.name = "menu";
    g_stats.name = "stats";
    g_runtime_ready.store(true);
    new_scene();

    /* the menu: center right, 10 of 1920 from the edge, and gone when closed */
    show(screen(true, false));
    frames(12);
    const std::size_t menu_widgets = root()->children.size();
    CHECK(menu_widgets > 10);
    const MonoObject* panel = named("id_vu_menu");
    CHECK(panel && near(panel->v.at("X") + panel->v.at("Width"), 1920 - 10 + 6));
    CHECK(near(panel->v.at("Y") + panel->v.at("Height") / 2, 540));
    const float menu_h = (54 + 50 * VU_MENU_ROWS + 130) / 2.0f;
    check_inside(1920 - 10 - 352, 540 - menu_h / 2, 352, menu_h);
    CHECK(named("id_vu_menu0")->text == "VALENTINEUNLOCK" && named("id_vu_menu0")->v.at("size") == 13);
    const float first = named("id_vu_row")->v.at("Y");
    show(screen(true, false, 2)); /* another row: moved, nothing added */
    frames(3);
    CHECK(near(named("id_vu_row")->v.at("Y"), first + 50));
    show(screen(false, false));
    frames(1);
    CHECK(root()->children.empty() && g_live_handles == 1);
    for (int i = 0; i < 20; ++i) { /* the reported bug: they piled up */
        show(screen(true, false));
        frames(3);
        CHECK(root()->children.size() == menu_widgets);
        show(screen(false, false));
        frames(2);
        CHECK(root()->children.empty());
    }

    /* the stats card, with and without the menu */
    show(screen(false, true));
    frames(20);
    const std::size_t stats_widgets = root()->children.size();
    CHECK(stats_widgets == 1 + VU_STATS_TEXTS + VU_BARS);
    check_inside(32, 135, 294, 114);
    const MonoObject* bar = named("id_vu_bar5");
    CHECK(near(bar->v.at("Y") + bar->v.at("Height"), 135 + 105 - 17 * 0.5f) || bar->v.at("Height") <= 2);
    CHECK(named("id_vu_bar20")->v.at("Height") > 15); /* the spike */
    show(screen(true, true));
    frames(20);
    CHECK(root()->children.size() == stats_widgets + menu_widgets);
    show(screen(false, true));
    frames(3);
    CHECK(root()->children.size() == stats_widgets);

    /* the payload went silent, or was stopped */
    g_screen_ms -= 3000;
    frames(1);
    CHECK(root()->children.empty() && g_live_handles == 1);

    /* another game's scene: nothing stays behind in the old one */
    show(screen(true, true));
    frames(40);
    MonoObject* old = root();
    new_scene();
    frames(50);
    CHECK(old->children.empty() && root()->children.size() == stats_widgets + menu_widgets);
    old = root();
    g_scene = nullptr; /* no game at all */
    frames(31);
    CHECK(old->children.empty() && g_live_handles == 0);
    new_scene();
    frames(50);
    CHECK(root()->children.size() == stats_widgets + menu_widgets);

    /* a library without RemoveFromParent: hidden all the same */
    g_can_remove = false;
    show(screen(false, false));
    frames(1);
    for (MonoObject* c : root()->children)
        CHECK(c->v.count("Visible") && c->v["Visible"] == 0);
    CHECK(g_live_handles == 1);
    g_can_remove = true;

    /* the stats card can't be drawn: the menu that turns it off still opens,
     * also when stats were on from the start (0.2.0 locked it out) */
    new_scene();
    g_can_create = false;
    show(screen(false, true));
    frames(5);
    CHECK(root()->children.empty());
    g_can_create = true;
    show(screen(true, true));
    frames(12);
    CHECK(root()->children.size() == menu_widgets && named("id_vu_menu0"));
    show(screen(true, false)); /* off and on: tried again */
    frames(2);
    show(screen(true, true));
    frames(20);
    CHECK(root()->children.size() == menu_widgets + stats_widgets);
    show(screen(false, false));
    frames(1);

    /* no pictures: every text is still there */
    g_can_load = false;
    show(screen(true, true));
    frames(20);
    CHECK(root()->children.size() == menu_widgets - 2 + VU_STATS_TEXTS);
    g_can_load = true;
    show(screen(false, false));
    frames(1);
    CHECK(root()->children.empty());

    /* an interface that counts in 4K pixels */
    g_root_w = 3840;
    g_root_h = 2160;
    show(screen(true, false));
    frames(12);
    check_inside(3840 - 20 - 704, 1080 - menu_h, 704, 2 * menu_h);
    CHECK(named("id_vu_menu0")->v.at("size") == 26);
    std::puts("renderer tests passed");
}

} // namespace
} // namespace common_fps::ps5::shellui

int main() {
    common_fps::ps5::shellui::test();
}
