// SPDX-License-Identifier: GPL-3.0-only
// HFS volumes (read only), resource forks and the Resource Manager. What the game changes in its own file (high
// scores, settings) is kept in a file of the port's, never in the player's image.
#include "toolbox.h"

#include <cstdio>
#include <cstring>

namespace macrecomp {

std::vector<Resource> g_app;
int16_t g_resError = 0;
static int s_curFile = 2;

std::vector<uint8_t> ReadFile(const std::string &path) {
    std::vector<uint8_t> data;
    if (FILE *f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        data.resize(static_cast<size_t>(std::max(0L, ftell(f))));
        fseek(f, 0, SEEK_SET);
        data.resize(fread(data.data(), 1, data.size(), f));
        fclose(f);
    }
    return data;
}
bool WriteFile(const std::string &path, const std::vector<uint8_t> &data) {
    const std::string temp = path + ".new";
    FILE *f = fopen(temp.c_str(), "wb");
    if (!f) {
        return false;
    }
    const bool good = fwrite(data.data(), 1, data.size(), f) == data.size();
    return (fclose(f) == 0) && good && rename(temp.c_str(), path.c_str()) == 0;
}

namespace {
    struct Bytes { // big-endian reads that stay inside
        const uint8_t *p;
        size_t n;
        uint32_t u8(size_t a) const { return a < n ? p[a] : 0; }
        uint32_t u16(size_t a) const { return (u8(a) << 8) | u8(a + 1); }
        uint32_t u32(size_t a) const { return (u16(a) << 16) | u16(a + 2); }
    };
} // namespace

std::vector<HfsFile> ReadHfs(const std::vector<uint8_t> &image, const std::function<bool(const std::string &)> &want) {
    std::vector<HfsFile> found;
    Bytes b{image.data(), image.size()};
    size_t vol = 0;
    if (b.u16(1024) != 0x4244) {
        for (uint32_t i = 1; i < 64 && b.u16(512 * i) == 0x504D; i++) {
            if (!strncmp(reinterpret_cast<const char *>(image.data()) + 512 * i + 48, "Apple_HFS", 32)) {
                vol = static_cast<size_t>(b.u32(512 * i + 8)) * 512;
                break;
            }
        }
        if (b.u16(vol + 1024) != 0x4244) {
            return found;
        }
    }
    const size_t mdb = vol + 1024, blockSize = b.u32(mdb + 20), first = vol + static_cast<size_t>(b.u16(mdb + 28)) * 512;
    std::map<std::pair<uint32_t, int>, std::vector<std::pair<uint32_t, uint32_t>>> overflow; // (file, fork) -> start, extents
    auto readFork = [&](size_t extents, uint32_t size, uint32_t file, int fork) {
        std::vector<uint8_t> out;
        auto add = [&](uint32_t start, uint32_t count) {
            const size_t at = first + start * blockSize, len = count * blockSize;
            if (at + len <= image.size() && out.size() < size) {
                out.insert(out.end(), image.begin() + static_cast<long>(at), image.begin() + static_cast<long>(at + len));
            }
        };
        for (int i = 0; i < 3; i++) {
            add(b.u16(extents + i * 4), b.u16(extents + i * 4 + 2));
        }
        for (auto &e : overflow[{file, fork}]) {
            add(e.first, e.second);
        }
        out.resize(std::min<size_t>(out.size(), size));
        return out;
    };
    auto eachLeaf = [](const std::vector<uint8_t> &tree, const std::function<void(const Bytes &, size_t, size_t)> &record) {
        Bytes t{tree.data(), tree.size()};
        const size_t nodeSize = t.u16(14 + 18);
        uint32_t node = t.u32(14 + 10);
        for (size_t guard = 0; node && nodeSize && guard < tree.size() / nodeSize; guard++) {
            const size_t at = node * nodeSize;
            for (uint32_t i = 0; i < t.u16(at + 10); i++) {
                const size_t key = at + t.u16(at + nodeSize - 2 * (i + 1));
                record(t, key, (key + 1 + t.u8(key) + 1) & ~size_t(1));
            }
            node = t.u32(at);
        }
    };
    const auto extentsTree = readFork(mdb + 134, b.u32(mdb + 130), 3, 0);
    eachLeaf(extentsTree, [&](const Bytes &t, size_t key, size_t data) {
        for (int i = 0; i < 3; i++) {
            if (t.u16(data + i * 4 + 2)) {
                overflow[{t.u32(key + 2), t.u8(key + 1) ? 1 : 0}].push_back({t.u16(data + i * 4), t.u16(data + i * 4 + 2)});
            }
        }
    });
    const auto catalog = readFork(mdb + 150, b.u32(mdb + 146), 4, 0);
    std::map<uint32_t, std::pair<uint32_t, std::string>> folders;
    struct Entry {
        uint32_t parent;
        std::string name;
        size_t at;
    };
    std::vector<Entry> files;
    Bytes t{catalog.data(), catalog.size()};
    eachLeaf(catalog, [&](const Bytes &, size_t key, size_t data) {
        const uint32_t parent = t.u32(key + 2);
        std::string name;
        for (uint32_t i = 0; i < t.u8(key + 6); i++) {
            name += static_cast<char>(t.u8(key + 7 + i));
        }
        if (t.u8(data) == 1) {
            folders[t.u32(data + 6)] = {parent, name};
        } else if (t.u8(data) == 2) {
            files.push_back({parent, name, data});
        }
    });
    for (const Entry &e : files) {
        std::string path = e.name;
        uint32_t parent = e.parent;
        for (int guard = 0; parent > 2 && guard < 32 && folders.count(parent); guard++) {
            path = folders[parent].second + "/" + path;
            parent = folders[parent].first;
        }
        if (want(path)) {
            HfsFile f;
            f.path = path;
            f.type = t.u32(e.at + 4), f.creator = t.u32(e.at + 8);
            // (its extents are in the catalog's copy, not at an offset of the image)
            const uint32_t id = t.u32(e.at + 20), size = t.u32(e.at + 36);
            std::vector<uint8_t> out;
            auto add = [&](uint32_t start, uint32_t count) {
                const size_t at = first + start * blockSize, len = count * blockSize;
                if (at + len <= image.size() && out.size() < size) {
                    out.insert(out.end(), image.begin() + static_cast<long>(at), image.begin() + static_cast<long>(at + len));
                }
            };
            for (int i = 0; i < 3; i++) {
                add(t.u16(e.at + 86 + i * 4), t.u16(e.at + 88 + i * 4));
            }
            for (auto &x : overflow[{id, 1}]) {
                add(x.first, x.second);
            }
            out.resize(std::min<size_t>(out.size(), size));
            f.resourceFork = std::move(out);
            found.push_back(std::move(f));
        }
    }
    return found;
}

std::vector<Resource> ParseResources(const std::vector<uint8_t> &fork) {
    std::vector<Resource> out;
    Bytes b{fork.data(), fork.size()};
    if (fork.size() < 32) {
        return out;
    }
    const size_t dataAt = b.u32(0), map = b.u32(4), types = map + b.u16(map + 24), names = map + b.u16(map + 26);
    for (uint32_t i = 0; i < ((b.u16(types) + 1) & 0xFFFF); i++) {
        const size_t ty = types + 2 + i * 8, refs = types + b.u16(ty + 6);
        for (uint32_t j = 0; j <= b.u16(ty + 4); j++) {
            const size_t r = refs + j * 12;
            Resource res;
            res.type = b.u32(ty);
            res.id = static_cast<int16_t>(b.u16(r));
            res.attrs = static_cast<uint8_t>(b.u8(r + 4));
            if (b.u16(r + 2) != 0xFFFF) {
                const size_t n = names + b.u16(r + 2);
                for (uint32_t k = 0; k < b.u8(n); k++) {
                    res.name += static_cast<char>(b.u8(n + 1 + k));
                }
            }
            const size_t at = dataAt + (b.u32(r + 4) & 0xFFFFFF), len = b.u32(at);
            if (at + 4 + len <= fork.size()) {
                res.data.assign(fork.begin() + static_cast<long>(at + 4), fork.begin() + static_cast<long>(at + 4 + len));
                out.push_back(std::move(res));
            }
        }
    }
    return out;
}

// The port's file of changes: "MRES", then for each: type, id, attributes, removed, name, length, data
static std::string SavePath() {
    return g_config.saveDir + "/" + g_config.app + ".save";
}
static void Save() {
    std::vector<uint8_t> out = {'M', 'R', 'E', 'S'};
    auto put32 = [&](uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) {
            out.push_back(static_cast<uint8_t>(v >> s));
        }
    };
    for (const Resource &r : g_app) {
        if (r.changed || r.removed) {
            put32(r.type), put32(static_cast<uint32_t>(r.id)), put32(r.attrs), put32(r.removed);
            put32(static_cast<uint32_t>(r.name.size()));
            out.insert(out.end(), r.name.begin(), r.name.end());
            put32(static_cast<uint32_t>(r.data.size()));
            out.insert(out.end(), r.data.begin(), r.data.end());
        }
    }
    if (!g_config.saveDir.empty() && !WriteFile(SavePath(), out)) {
        fprintf(stderr, "macrecomp: could not write %s\n", SavePath().c_str());
    }
}

Resource *FindResource(uint32_t type, int id) {
    for (Resource &r : g_app) {
        if (r.type == type && r.id == id && !r.removed) {
            return &r;
        }
    }
    return nullptr;
}

void LoadResources() {
    s_curFile = 2, g_resError = 0;
    const auto saved = g_config.saveDir.empty() ? std::vector<uint8_t>() : ReadFile(SavePath());
    Bytes b{saved.data(), saved.size()};
    size_t at = 4;
    while (b.u32(0) == OSType("MRES") && at + 24 <= saved.size()) {
        Resource r;
        r.type = b.u32(at), r.id = static_cast<int>(b.u32(at + 4)), r.attrs = static_cast<uint8_t>(b.u32(at + 8));
        r.removed = b.u32(at + 12), r.changed = true;
        const size_t name = b.u32(at + 16);
        at += 20;
        if (name > 255 || at + name + 4 > saved.size()) {
            break;
        }
        r.name.assign(reinterpret_cast<const char *>(saved.data()) + at, name);
        at += name;
        const size_t size = b.u32(at);
        at += 4;
        if (size > saved.size() - at) {
            break;
        }
        r.data.assign(saved.begin() + static_cast<long>(at), saved.begin() + static_cast<long>(at + size));
        at += size;
        bool there = false;
        for (Resource &old : g_app) {
            if (old.type == r.type && old.id == r.id) {
                old = r;
                there = true;
            }
        }
        if (!there) {
            g_app.push_back(r);
        }
    }
}

static uint32_t Load(Resource *r) {
    g_resError = r ? 0 : -192;
    if (!r) {
        return 0;
    }
    if (!r->handle) {
        r->handle = HandleOf(r->data.data(), r->data.size());
    }
    return r->handle;
}
uint32_t LoadResource(uint32_t type, int id) {
    return Load(FindResource(type, id));
}
static Resource *OfHandle(uint32_t h) {
    for (Resource &r : g_app) {
        if (h && r.handle == (h & 0xFFFFFF) && !r.removed) {
            g_resError = 0;
            return &r;
        }
    }
    g_resError = -192;
    return nullptr;
}
static void Keep(Resource &r) { // its data taken back from memory
    r.data = HandleData(r.handle);
    r.changed = true;
}

bool ResourceTrap(M68K &c, uint16_t t) {
    switch (t) {
    case 0xA81F: case 0xA9A0: case 0xA9BC: case 0xA9B9: { // Get1Resource, GetResource, GetPicture, GetCursor
        const int id = static_cast<int16_t>(Pop16());
        const uint32_t type = t == 0xA9BC ? OSType("PICT") : t == 0xA9B9 ? OSType("CURS") : Pop32();
        uint32_t h = LoadResource(type, id);
        if (!h && t == 0xA9B9) { // (the system's cursors: the host has its own)
            h = NewHandle(68);
            g_resError = 0;
        }
        w32(c.a[7], h);
        return true;
    }
    case 0xA9A1: { // GetNamedResource
        const std::string name = rstr(Pop32());
        const uint32_t type = Pop32();
        Resource *found = nullptr;
        for (Resource &r : g_app) {
            if (r.type == type && !r.removed && r.name.size() == name.size() && !strcasecmp(r.name.c_str(), name.c_str())) {
                found = &r;
                break;
            }
        }
        w32(c.a[7], Load(found));
        return true;
    }
    case 0xA9A2: Pop32(); return true;
    case 0xA9A3: { // ReleaseResource
        const uint32_t h = Pop32();
        if (Resource *r = OfHandle(h)) {
            if (!(r->attrs & 2)) {
                DisposeHandle(h);
                r->handle = 0;
            }
        }
        return true;
    }
    case 0xA992: // DetachResource
        if (Resource *r = OfHandle(Pop32())) {
            r->handle = 0;
        }
        return true;
    case 0xA9A4: { // HomeResFile
        Resource *r = OfHandle(Pop32());
        w16(c.a[7], r ? 2 : 0xFFFF);
        return true;
    }
    case 0xA9A6: { // GetResAttrs
        Resource *r = OfHandle(Pop32());
        w16(c.a[7], r ? r->attrs : 0);
        return true;
    }
    case 0xA9A7: { // SetResAttrs
        const uint32_t attrs = Pop16();
        if (Resource *r = OfHandle(Pop32())) {
            r->attrs = static_cast<uint8_t>(attrs);
        }
        return true;
    }
    case 0xA9A9: { // SetResInfo
        const uint32_t name = Pop32();
        const int id = static_cast<int16_t>(Pop16());
        if (Resource *r = OfHandle(Pop32())) {
            if (r->id != id) { // (the saved changes are by number: the old one goes)
                Resource gone;
                gone.type = r->type, gone.id = r->id, gone.removed = true;
                r->id = id;
                r->changed = true;
                if (name) {
                    r->name = rstr(name);
                }
                g_app.push_back(gone);
            } else if (name) {
                r->name = rstr(name);
                r->changed = true;
            }
        }
        return true;
    }
    case 0xA9AA: // ChangedResource
        if (Resource *r = OfHandle(Pop32())) {
            r->attrs |= 2;
        }
        return true;
    case 0xA9AB: { // AddResource
        const uint32_t name = Pop32();
        const int id = static_cast<int16_t>(Pop16());
        const uint32_t type = Pop32(), h = Pop32() & 0xFFFFFF;
        Resource r;
        r.type = type, r.id = id, r.handle = h, r.attrs = 2;
        r.name = name ? rstr(name) : "";
        Keep(r);
        for (size_t i = 0; i < g_app.size(); i++) { // (a removed one's place)
            if (g_app[i].type == type && g_app[i].id == id && g_app[i].removed) {
                g_app.erase(g_app.begin() + static_cast<long>(i));
                break;
            }
        }
        g_app.push_back(r);
        g_resError = 0;
        return true;
    }
    case 0xA9AD: // RemoveResource
        if (Resource *r = OfHandle(Pop32())) {
            r->removed = true;
            r->handle = 0;
        }
        return true;
    case 0xA9B0: // WriteResource
        if (Resource *r = OfHandle(Pop32())) {
            if (r->attrs & 2) {
                Keep(*r);
                r->attrs &= ~2;
                Save();
            }
        }
        return true;
    case 0xA999: case 0xA99A: { // UpdateResFile, CloseResFile
        Pop16();
        for (Resource &r : g_app) {
            if (r.handle && (r.attrs & 2)) {
                Keep(r);
                r.attrs &= ~2;
            }
        }
        Save();
        g_resError = 0;
        return true;
    }
    case 0xA9AF: w16(c.a[7], static_cast<uint16_t>(g_resError)); return true;
    case 0xA994: w16(c.a[7], static_cast<uint16_t>(s_curFile)); return true;
    case 0xA998: Pop16(); g_resError = 0; return true;
    case 0xA997: // OpenResFile: only the application's own is there
        Pop32();
        w16(c.a[7], 0xFFFF);
        g_resError = -43;
        return true;
    case 0xA9B1: Pop32(); g_resError = -61; return true; // CreateResFile
    default: return false;
    }
}

} // namespace macrecomp
