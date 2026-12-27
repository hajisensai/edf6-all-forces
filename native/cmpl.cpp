// CMPL (Okumura LZSS, N=4096, F=18, THRESHOLD=2) for the installer's generators, loaded by pylib/mdb.py via ctypes.
// A port of mdb.cmpl_compress / mdb.cmpl_decompress: the same binary-search-tree encoder (its tree in int16 nodes,
// its key compare a word at a time), so the same bytes (tests/test_native_cmpl.py compares both on every input it
// builds). The pure Python versions stay the reference and the fallback when this DLL is not built (a dev checkout
// without build.cmd).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <intrin.h>

namespace {

constexpr int N = 4096, F = 18, TH = 2, NIL = N;

// The first i in 1..F-1 where a[i] != b[i], F when 1..F-1 all match: the reference's compare loop, 8 bytes at a time.
// Bytes are compared as little-endian words: the lowest set bit of the XOR is the first byte that differs.
inline int first_diff(const uint8_t* a, const uint8_t* b) {
    uint64_t x, y;
    unsigned long bit;
    std::memcpy(&x, a + 1, 8); std::memcpy(&y, b + 1, 8);
    if (_BitScanForward64(&bit, x ^ y)) return 1 + int(bit >> 3);
    std::memcpy(&x, a + 9, 8); std::memcpy(&y, b + 9, 8);
    if (_BitScanForward64(&bit, x ^ y)) return 9 + int(bit >> 3);
    return a[17] != b[17] ? 17 : F;
}

struct Encoder {
    uint8_t text[N + F - 1] = {};
    struct Node { int16_t l, r, d, pad; };          // the tree as the reference's lson / rson / dad: 0..N+256 fit int16
    Node t[N + 257];
    int mpos = 0, mlen = 0;

    static const Node* initial_table() {
        static const struct Table {
            Node t[N + 257];
            Table() {
                for (auto& x : t) x = Node{int16_t(NIL), int16_t(NIL), int16_t(NIL), 0};
            }
        } init;
        return init.t;
    }

    Encoder() { reset(); }

    void reset() {
        std::memset(text, 0, sizeof(text));
        std::memcpy(t, initial_table(), sizeof(t));
        mpos = 0;
        mlen = 0;
    }

    void insert(int r) {
        int cmp = 1;
        const int key = r;
        int p = N + 1 + text[key];
        t[r].r = t[r].l = int16_t(NIL);
        mlen = 0;
        for (;;) {
            if (cmp >= 0) {
                if (t[p].r != NIL) {
                    p = t[p].r;
                } else {
                    t[p].r = int16_t(r);
                    t[r].d = int16_t(p);
                    return;
                }
            } else {
                if (t[p].l != NIL) {
                    p = t[p].l;
                } else {
                    t[p].l = int16_t(r);
                    t[r].d = int16_t(p);
                    return;
                }
            }
            int i = first_diff(text + key, text + p);
            cmp = i < F ? int(text[key + i]) - int(text[p + i]) : 0;
            if (i > mlen) {
                mpos = p;
                mlen = i;
                if (mlen >= F) break;
            }
        }
        t[r].d = t[p].d;
        t[r].l = t[p].l;
        t[r].r = t[p].r;
        t[t[p].l].d = int16_t(r);
        t[t[p].r].d = int16_t(r);
        if (t[t[p].d].r == p) t[t[p].d].r = int16_t(r);
        else t[t[p].d].l = int16_t(r);
        t[p].d = int16_t(NIL);
    }

    void remove(int p) {
        if (t[p].d == NIL) return;
        int q;
        if (t[p].r == NIL) {
            q = t[p].l;
        } else if (t[p].l == NIL) {
            q = t[p].r;
        } else {
            q = t[p].l;
            if (t[q].r != NIL) {
                while (t[q].r != NIL) q = t[q].r;
                t[t[q].d].r = t[q].l;
                t[t[q].l].d = t[q].d;
                t[q].l = t[p].l;
                t[t[p].l].d = int16_t(q);
            }
            t[q].r = t[p].r;
            t[t[p].r].d = int16_t(q);
        }
        t[q].d = t[p].d;
        if (t[t[p].d].r == p) t[t[p].d].r = int16_t(q);
        else t[t[p].d].l = int16_t(q);
        t[p].d = int16_t(NIL);
    }
};

}  // namespace

// The worst case of the stream after the 8-byte header: every byte a literal, one flag byte per eight.
extern "C" __declspec(dllexport) size_t edf6_cmpl_bound(size_t n) {
    return 8 + n + (n + 7) / 8;
}

// `out` holds edf6_cmpl_bound(n) bytes; returns the stream's length (header included).
extern "C" __declspec(dllexport) size_t edf6_cmpl_compress(const uint8_t* data, size_t n, uint8_t* out) {
    size_t o = 0;
    out[o++] = 'C'; out[o++] = 'M'; out[o++] = 'P'; out[o++] = 'L';
    const uint32_t size = uint32_t(n);
    out[o++] = uint8_t(size >> 24); out[o++] = uint8_t(size >> 16); out[o++] = uint8_t(size >> 8); out[o++] = uint8_t(size);
    if (n == 0) return o;
    thread_local Encoder enc;
    enc.reset();
    Encoder* e = &enc;
    uint8_t code[17] = {};
    int cptr = 1;
    unsigned mask = 1;
    int s = 0, r = N - F;
    size_t src = 0;
    int length = 0;
    while (length < F && src < n) e->text[r + length++] = data[src++];
    for (int i = 1; i <= F; ++i) e->insert(r - i);
    e->insert(r);
    for (;;) {
        if (e->mlen > length) e->mlen = length;
        if (e->mlen <= TH) {
            e->mlen = 1;
            code[0] |= uint8_t(mask);
            code[cptr++] = e->text[r];
        } else {
            code[cptr] = uint8_t((e->mpos >> 4) & 0xFF);   // the game stores the position high byte first
            code[cptr + 1] = uint8_t(((e->mpos & 0xF) << 4) | (e->mlen - (TH + 1)));
            cptr += 2;
        }
        mask = (mask << 1) & 0xFF;
        if (mask == 0) {
            for (int k = 0; k < cptr; ++k) out[o++] = code[k];
            code[0] = 0;
            cptr = 1;
            mask = 1;
        }
        const int last = e->mlen;
        int i = 0;
        while (i < last && src < n) {
            const uint8_t c = data[src++];
            e->remove(s);
            e->text[s] = c;
            if (s < F - 1) e->text[s + N] = c;
            s = (s + 1) & (N - 1);
            r = (r + 1) & (N - 1);
            e->insert(r);
            ++i;
        }
        while (i < last) {
            ++i;
            e->remove(s);
            s = (s + 1) & (N - 1);
            r = (r + 1) & (N - 1);
            if (--length) e->insert(r);
        }
        if (length <= 0) break;
    }
    if (cptr > 1)
        for (int k = 0; k < cptr; ++k) out[o++] = code[k];
    return o;
}

// The stream after the 8-byte header into `out` (`size` bytes, the header's); returns how many bytes it gave, less
// than `size` when the stream ends first (the caller says so as mdb.cmpl_decompress does).
extern "C" __declspec(dllexport) size_t edf6_cmpl_decompress(const uint8_t* data, size_t n, uint8_t* out, size_t size) {
    uint8_t win[N] = {};
    unsigned r = 0xFEE;
    size_t produced = 0, i = 0;
    unsigned flags = 0;
    while (produced < size && i < n) {
        flags >>= 1;
        if (!(flags & 0x100)) {
            flags = data[i++] | 0xFF00u;
        }
        if (flags & 1) {
            if (i >= n) break;
            const uint8_t c = data[i++];
            out[produced++] = c;
            win[r] = c;
            r = (r + 1) & 0xFFF;
            continue;
        }
        if (i + 2 > n) break;
        const unsigned b0 = data[i], b1 = data[i + 1];
        i += 2;
        const unsigned off = (b0 << 4) | (b1 >> 4);
        for (unsigned k = 0; k < (b1 & 0xF) + 3u; ++k) {
            const uint8_t c = win[(off + k) & 0xFFF];
            if (produced < size) out[produced] = c;   // past `size` the Python version trims what it appended
            ++produced;
            win[r] = c;
            r = (r + 1) & 0xFFF;
        }
    }
    return produced < size ? produced : size;
}

// Convenience wrapper taking the full CMPL buffer (8-byte header included) so Python avoids a slice copy.
extern "C" __declspec(dllexport) size_t edf6_cmpl_decompress_full(const uint8_t* data, size_t n, uint8_t* out, size_t size) {
    if (n < 8) return 0;
    return edf6_cmpl_decompress(data + 8, n - 8, out, size);
}
