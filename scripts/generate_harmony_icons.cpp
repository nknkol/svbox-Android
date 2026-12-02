#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <zlib.h>

struct RGBA {
    double r, g, b, a;
};

static inline double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
static inline double lerp(double a, double b, double t) { return a + (b - a) * t; }
static inline double smoothstep(double e0, double e1, double x) {
    double t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

static inline RGBA over(RGBA dst, RGBA src) {
    double sa = clamp01(src.a);
    double da = clamp01(dst.a);
    double outA = sa + da * (1.0 - sa);
    if (outA <= 1e-9) return {0, 0, 0, 0};
    return {
        (src.r * sa + dst.r * da * (1.0 - sa)) / outA,
        (src.g * sa + dst.g * da * (1.0 - sa)) / outA,
        (src.b * sa + dst.b * da * (1.0 - sa)) / outA,
        outA
    };
}

static inline double sdRoundedBox(double x, double y, double cx, double cy, double hx, double hy, double r) {
    double px = std::fabs(x - cx) - (hx - r);
    double py = std::fabs(y - cy) - (hy - r);
    double ox = px > 0.0 ? px : 0.0;
    double oy = py > 0.0 ? py : 0.0;
    double inside = std::min(std::max(px, py), 0.0);
    return std::hypot(ox, oy) + inside - r;
}

static inline double sdSquircle(double x, double y, double cx, double cy, double halfSize, double p = 4.6) {
    double dx = std::fabs(x - cx) / halfSize;
    double dy = std::fabs(y - cy) / halfSize;
    double v = std::pow(std::pow(dx, p) + std::pow(dy, p), 1.0 / p);
    return (v - 1.0) * halfSize;
}

static inline double sdCapsule(double x, double y, double ax, double ay, double bx, double by, double r) {
    double pax = x - ax, pay = y - ay;
    double bax = bx - ax, bay = by - ay;
    double h = clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay + 1e-12));
    return std::hypot(pax - bax * h, pay - bay * h) - r;
}

static inline double sdCircle(double x, double y, double cx, double cy, double r) {
    return std::hypot(x - cx, y - cy) - r;
}

static inline double sdDomeShape(double x, double y, double ex, double ey, double domeR) {
    double dCirc = sdCircle(x, y, ex, ey, domeR);
    double dClipBottom = y - (ey + 8.0);
    double k = 16.0;
    double h = clamp01(0.5 - 0.5 * (dClipBottom - dCirc) / k);
    return lerp(dClipBottom, dCirc, h) + k * h * (1.0 - h);
}

static RGBA evalBackground(double x, double y) {
    double u = x / 1024.0;
    double v = y / 1024.0;

    // Rich HarmonyOS luminous azure-cobalt -> oceanic teal gradient
    double diag = clamp01(0.54 * u + 0.66 * v - 0.10);
    double r = lerp(12.0 / 255.0, 10.0 / 255.0, diag);
    double g = lerp(42.0 / 255.0, 102.0 / 255.0, diag);
    double b = lerp(102.0 / 255.0, 122.0 / 255.0, diag);

    // Top-left HarmonyOS electric blue light bloom
    double d1 = std::hypot((u - 0.15) * 1.15, (v - 0.14) * 1.15);
    double glow1 = std::exp(-d1 * d1 * 2.5);
    r += glow1 * 0.13;
    g += glow1 * 0.39;
    b += glow1 * 0.76;

    // Bottom-right Android-Space emerald-aqua atmospheric glow
    double d2 = std::hypot((u - 0.85) * 1.1, (v - 0.85) * 1.1);
    double glow2 = std::exp(-d2 * d2 * 2.35);
    r += glow2 * 0.05;
    g += glow2 * 0.60;
    b += glow2 * 0.40;

    // Soft center luminosity
    double dc = std::hypot(u - 0.50, v - 0.46);
    double glowC = std::exp(-dc * dc * 3.8);
    r += glowC * 0.05;
    g += glowC * 0.14;
    b += glowC * 0.18;

    double edge = clamp01((std::hypot(u - 0.5, v - 0.5) - 0.50) * 1.7);
    double vig = 1.0 - edge * 0.15;
    return { clamp01(r * vig), clamp01(g * vig), clamp01(b * vig), 1.0 };
}

static RGBA evalForeground(double sx, double sy) {
    RGBA col = {0, 0, 0, 0};

    // Optically centered dual-layer spatial window cards strictly within 682x682 safe zone
    double bx = 476.0, by = 476.0, bHalf = 226.0;
    double dBack = sdSquircle(sx, sy, bx, by, bHalf, 4.4);

    // Soft ambient shadow under back card
    double dBackSh = sdSquircle(sx, sy - 16.0, bx, by, bHalf + 3.0, 4.4);
    if (dBackSh < 50.0) {
        double shA = 0.20 * (1.0 - smoothstep(-10.0, 48.0, dBackSh));
        col = over(col, { 0.01, 0.05, 0.12, shA });
    }

    if (dBack < 2.0) {
        double mask = 1.0 - smoothstep(-1.0, 1.0, dBack);
        double lu = clamp01((sx - (bx - bHalf)) / (2.0 * bHalf));
        double lv = clamp01((sy - (by - bHalf)) / (2.0 * bHalf));

        double gr = lerp(0.76, 0.38, 0.5 * lu + 0.5 * lv);
        double gg = lerp(0.94, 0.80, 0.5 * lu + 0.5 * lv);
        double gb = lerp(1.00, 0.97, 0.5 * lu + 0.5 * lv);
        double ga = lerp(0.44, 0.24, lv);

        // Luminous top-left glass rim highlight
        double rim = (1.0 - smoothstep(0.0, 6.0, -dBack)) * smoothstep(1.0, 0.0, 0.55 * lu + 0.45 * lv);
        gr = clamp01(gr + rim * 0.45);
        gg = clamp01(gg + rim * 0.45);
        gb = clamp01(gb + rim * 0.45);
        ga = clamp01(ga + rim * 0.36);

        col = over(col, { gr, gg, gb, ga * mask });

        // HarmonyOS window header micro-dots (top-left of back card)
        double dotY = by - bHalf + 52.0;
        double dDot1 = sdCircle(sx, sy, bx - bHalf + 56.0, dotY, 10.0);
        double dDot2 = sdCircle(sx, sy, bx - bHalf + 90.0, dotY, 10.0);
        double dotMask = std::max(1.0 - smoothstep(-1.0, 1.0, dDot1), 1.0 - smoothstep(-1.0, 1.0, dDot2));
        if (dotMask > 0.0) {
            col = over(col, { 1.0, 1.0, 1.0, 0.58 * dotMask * mask });
        }
    }

    // Front hero floating spatial tile
    double fx = 548.0, fy = 548.0, fHalf = 226.0;

    double dFrontSh = sdSquircle(sx - 5.0, sy - 20.0, fx, fy, fHalf + 1.0, 4.4);
    if (dFrontSh < 62.0) {
        double shA = 0.32 * (1.0 - smoothstep(-10.0, 58.0, dFrontSh));
        col = over(col, { 0.01, 0.08, 0.15, shA });
    }

    double dFront = sdSquircle(sx, sy, fx, fy, fHalf, 4.4);
    if (dFront < 2.0) {
        double mask = 1.0 - smoothstep(-1.0, 1.0, dFront);
        double lu = clamp01((sx - (fx - fHalf)) / (2.0 * fHalf));
        double lv = clamp01((sy - (fy - fHalf)) / (2.0 * fHalf));

        double tr = lerp(1.00, 0.90, 0.45 * lu + 0.55 * lv);
        double tg = lerp(1.00, 0.99, 0.45 * lu + 0.55 * lv);
        double tb = lerp(1.00, 0.97, 0.45 * lu + 0.55 * lv);

        double sheen = smoothstep(0.65, 0.0, lv) * 0.05;
        tr = clamp01(tr + sheen);
        tg = clamp01(tg + sheen);
        tb = clamp01(tb + sheen);

        double rimBand = 1.0 - smoothstep(0.0, 5.0, -dFront);
        double topLeft = smoothstep(1.1, 0.1, 0.5 * lu + 0.5 * lv);
        tr = clamp01(tr + rimBand * (topLeft * 0.12 - (1.0 - topLeft) * 0.05));
        tg = clamp01(tg + rimBand * (topLeft * 0.12));
        tb = clamp01(tb + rimBand * (topLeft * 0.12 + (1.0 - topLeft) * 0.02));

        col = over(col, { tr, tg, tb, 0.98 * mask });

        // Core Android-Space geometric dome + precision antennae + spatial dock bar
        double ex = fx;
        double ey = fy + 44.0;
        double domeR = 114.0;

        double dDome = sdDomeShape(sx, sy, ex, ey, domeR);
        double dAntL = sdCapsule(sx, sy, ex - 52.0, ey - 94.0, ex - 82.0, ey - 144.0, 10.5);
        double dAntR = sdCapsule(sx, sy, ex + 52.0, ey - 94.0, ex + 82.0, ey - 144.0, 10.5);
        double dBar = sdRoundedBox(sx, sy, ex, ey + 44.0, 102.0, 14.0, 14.0);
        double dGlyph = std::min(dDome, std::min(dAntL, dAntR));

        // Clean shape-exact soft shadow under dome & bar
        double dDomeSh = sdDomeShape(sx, sy - 7.0, ex, ey, domeR);
        double dBarSh = sdRoundedBox(sx, sy - 6.0, ex, ey + 44.0, 102.0, 14.0, 14.0);
        double dShapeSh = std::min(dDomeSh, dBarSh);
        if (dShapeSh < 20.0) {
            double gsh = 0.12 * (1.0 - smoothstep(-4.0, 18.0, dShapeSh));
            col = over(col, { 0.02, 0.42, 0.36, gsh * mask });
        }

        if (dGlyph < 2.0) {
            double gMask = (1.0 - smoothstep(-1.0, 1.0, dGlyph)) * mask;
            double gu = clamp01((sx - (ex - domeR)) / (2.0 * domeR));
            double gv = clamp01((sy - (ey - 144.0)) / 160.0);

            // Vibrant luminous emerald (#14DC82) -> HarmonyOS ocean-cyan (#0C98E8)
            double gradT = clamp01(0.48 * gu + 0.52 * gv);
            double gr = lerp(20.0 / 255.0, 12.0 / 255.0, gradT);
            double gg = lerp(224.0 / 255.0, 162.0 / 255.0, gradT);
            double gb = lerp(136.0 / 255.0, 232.0 / 255.0, gradT);

            // Glossy crown highlight
            double dSpec = std::hypot((sx - (ex - 26.0)) * 0.9, (sy - (ey - 76.0)) * 1.45) / 86.0;
            double spec = std::exp(-dSpec * dSpec * 2.2) * 0.22;
            gr = clamp01(gr + spec);
            gg = clamp01(gg + spec);
            gb = clamp01(gb + spec);

            col = over(col, { gr, gg, gb, gMask });

            // Crisp bright optical dots
            double eyeY = ey - 36.0;
            double dEyeL = sdCircle(sx, sy, ex - 44.0, eyeY, 13.5);
            double dEyeR = sdCircle(sx, sy, ex + 44.0, eyeY, 13.5);
            double eyeMask = std::max(1.0 - smoothstep(-1.0, 1.0, dEyeL), 1.0 - smoothstep(-1.0, 1.0, dEyeR));
            if (eyeMask > 0.0) {
                col = over(col, { 1.0, 1.0, 1.0, 0.99 * eyeMask * gMask });
            }
        }

        if (dBar < 2.0) {
            double bMask = (1.0 - smoothstep(-1.0, 1.0, dBar)) * mask;
            double bu = clamp01((sx - (ex - 102.0)) / 204.0);
            double br = lerp(18.0 / 255.0, 22.0 / 255.0, bu);
            double bg = lerp(206.0 / 255.0, 150.0 / 255.0, bu);
            double bb = lerp(154.0 / 255.0, 246.0 / 255.0, bu);
            col = over(col, { br, bg, bb, 0.92 * bMask });
        }
    }

    return col;
}

static void writeBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((v >> 24) & 0xFF);
    out.push_back((v >> 16) & 0xFF);
    out.push_back((v >> 8) & 0xFF);
    out.push_back(v & 0xFF);
}

static void writeChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    writeBE32(out, static_cast<uint32_t>(len));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + start, static_cast<uInt>(4 + len));
    writeBE32(out, static_cast<uint32_t>(crc));
}

static bool savePng(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (1 + 4 * w));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        const uint8_t* row = &rgba[static_cast<size_t>(y) * w * 4];
        raw.insert(raw.end(), row, row + 4 * w);
    }
    uLongf compLen = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> comp(compLen);
    if (compress2(comp.data(), &compLen, raw.data(), static_cast<uLong>(raw.size()), 9) != Z_OK) return false;
    comp.resize(compLen);

    std::vector<uint8_t> png;
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), sig, sig + 8);
    uint8_t ihdr[13] = {
        uint8_t((w >> 24) & 0xFF), uint8_t((w >> 16) & 0xFF), uint8_t((w >> 8) & 0xFF), uint8_t(w & 0xFF),
        uint8_t((h >> 24) & 0xFF), uint8_t((h >> 16) & 0xFF), uint8_t((h >> 8) & 0xFF), uint8_t(h & 0xFF),
        8, 6, 0, 0, 0
    };
    writeChunk(png, "IHDR", ihdr, 13);
    writeChunk(png, "IDAT", comp.data(), comp.size());
    writeChunk(png, "IEND", nullptr, 0);

    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    std::fwrite(png.data(), 1, png.size(), fp);
    std::fclose(fp);
    return true;
}

static uint8_t toByte(double v) {
    int iv = static_cast<int>(std::lround(clamp01(v) * 255.0));
    return static_cast<uint8_t>(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
}

template <typename Fn>
static std::vector<uint8_t> renderSSAA(int w, int h, int ss, Fn eval) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    double invSS = 1.0 / ss;
    double scaleX = 1024.0 / w;
    double scaleY = 1024.0 / h;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double pr = 0, pg = 0, pb = 0, pa = 0;
            for (int sy = 0; sy < ss; ++sy) {
                for (int sx = 0; sx < ss; ++sx) {
                    double px = (x + (sx + 0.5) * invSS) * scaleX;
                    double py = (y + (sy + 0.5) * invSS) * scaleY;
                    RGBA c = eval(px, py);
                    pr += c.r * c.a;
                    pg += c.g * c.a;
                    pb += c.b * c.a;
                    pa += c.a;
                }
            }
            double n = static_cast<double>(ss * ss);
            double a = pa / n;
            double r = a > 1e-9 ? (pr / pa) : 0.0;
            double g = a > 1e-9 ? (pg / pa) : 0.0;
            double b = a > 1e-9 ? (pb / pa) : 0.0;
            size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            out[idx + 0] = toByte(r);
            out[idx + 1] = toByte(g);
            out[idx + 2] = toByte(b);
            out[idx + 3] = toByte(a);
        }
    }
    return out;
}

int main() {
    const std::string outDir = "/tmp/svbox_icons";
    std::system(("mkdir -p " + outDir).c_str());

    // 1. Layered background (1024x1024, 100% opaque, full-bleed square)
    auto bg1024 = renderSSAA(1024, 1024, 2, [](double x, double y) {
        return evalBackground(x, y);
    });
    savePng(outDir + "/background.png", 1024, 1024, bg1024);

    // 2. Layered foreground (1024x1024, transparent bg, centered in 682x682 safe zone)
    auto fg1024 = renderSSAA(1024, 1024, 3, [](double x, double y) {
        return evalForeground(x, y);
    });
    savePng(outDir + "/foreground.png", 1024, 1024, fg1024);

    // 3. Splash startIcon (256x256, squircle-masked luminous badge with transparent exterior —
    //    crisp on both Light #FFFFFF and Dark splash backgrounds!)
    auto start256 = renderSSAA(256, 256, 4, [](double x, double y) {
        double d = sdSquircle(x, y, 512.0, 512.0, 464.0, 4.5);
        if (d > 2.0) return RGBA{0, 0, 0, 0};
        RGBA icon = over(evalBackground(x, y), evalForeground(x, y));
        double mask = 1.0 - smoothstep(-1.2, 1.2, d);
        return RGBA{ icon.r, icon.g, icon.b, mask };
    });
    savePng(outDir + "/startIcon.png", 256, 256, start256);

    // 4. AppGallery full-bleed opaque right-angle store icons (1024x1024 & 216x216 — exact AGC spec)
    auto comp1024 = renderSSAA(1024, 1024, 3, [](double x, double y) {
        return over(evalBackground(x, y), evalForeground(x, y));
    });
    savePng(outDir + "/appgallery-icon-1024.png", 1024, 1024, comp1024);

    auto comp216 = renderSSAA(216, 216, 4, [](double x, double y) {
        return over(evalBackground(x, y), evalForeground(x, y));
    });
    savePng(outDir + "/appgallery-icon-216.png", 216, 216, comp216);

    // 5. Squircle preview on neutral backdrop
    auto prev512 = renderSSAA(512, 512, 3, [](double x, double y) {
        double d = sdSquircle(x, y, 512.0, 512.0, 468.0, 4.5);
        if (d > 2.0) return RGBA{0.94, 0.95, 0.97, 1.0};
        RGBA icon = over(evalBackground(x, y), evalForeground(x, y));
        double mask = 1.0 - smoothstep(-1.2, 1.2, d);
        return over(RGBA{0.94, 0.95, 0.97, 1.0}, RGBA{icon.r, icon.g, icon.b, mask});
    });
    savePng(outDir + "/preview-squircle-512.png", 512, 512, prev512);

    std::printf("Polished HarmonyOS icons rendered!\n");
    return 0;
}
