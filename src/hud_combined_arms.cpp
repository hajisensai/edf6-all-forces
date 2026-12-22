// HUD & Pre-Deployment Tactical Minimap for the Combined Arms Plain Assault mission
// (src/combined_arms.h, src/combined_arms_logic.h). Drawn inside hud.cpp HudDraw using the native quad & text primitives.
#include "hud_internal.h"
#include "combined_arms.h"
#include "i18n.h"

namespace crew {

namespace hudi {
namespace {
using namespace combined_arms;

alignas(16) const float kBgModal[4] = {0.02f, 0.05f, 0.09f, 0.90f};
alignas(16) const float kBgMap[4] = {0.05f, 0.11f, 0.08f, 0.92f};
alignas(16) const float kRunwayFill[4] = {0.22f, 0.27f, 0.32f, 0.92f};
alignas(16) const float kAirZone[4] = {0.15f, 0.45f, 0.72f, 0.25f};
alignas(16) const float kFarpZone[4] = {0.22f, 0.62f, 0.35f, 0.25f};
alignas(16) const float kEnemyZone[4] = {0.75f, 0.18f, 0.15f, 0.22f};
alignas(16) const float kCardNormal[4] = {0.06f, 0.12f, 0.18f, 0.85f};
alignas(16) const float kCardHover[4] = {0.10f, 0.22f, 0.32f, 0.92f};
alignas(16) const float kCardSelected[4] = {0.14f, 0.34f, 0.48f, 0.96f};
alignas(16) const float kCardPressed[4] = {0.03f, 0.06f, 0.10f, 0.98f};
alignas(16) const float kReadyOff[4] = {0.08f, 0.28f, 0.17f, 0.96f};
alignas(16) const float kReadyOn[4] = {0.13f, 0.47f, 0.28f, 0.98f};
alignas(16) const float kReadyHover[4] = {0.10f, 0.37f, 0.35f, 0.98f};
alignas(16) const float kCaWhite[4] = {0.95f, 0.98f, 1.0f, 1.0f};
alignas(16) const float kCaMuted[4] = {0.65f, 0.78f, 0.86f, 0.90f};

const wchar_t* RoleTitle(Role r) noexcept {
    switch (r) {
    case Role::ground:        return EDF_TR(L"[1] 地面部队（装甲 / 步兵）");
    case Role::heli:          return EDF_TR(L"[2] 直升机分队（前线 FARP）");
    case Role::fighter:       return EDF_TR(L"[3] 战斗机中队（前线机场）");
    case Role::strike:        return EDF_TR(L"[4] 对地攻击机（前线机场）");
    case Role::gunshipPilot:  return EDF_TR(L"[5] 炮舰机 · 飞行员（前线机场）");
    case Role::gunshipGunner: return EDF_TR(L"[6] 炮舰机 · 侧炮手（前线机场）");
    default:                  return EDF_TR(L"未知编队");
    }
}

// A button's text with its key for the device in use: "[1] ..." without its number with a pad, "... [Enter]" as "... [A]".
void Caption(const wchar_t* word, bool pad, wchar_t* out, std::size_t size) noexcept {
    const wchar_t* lead = word[0] == L'[' ? std::wcsstr(word, L"] ") : nullptr;
    if (pad && lead) word = lead + 2;
    const wchar_t* tail = std::wcsstr(word, L" [");
    if (pad && tail) _snwprintf_s(out, size, _TRUNCATE, L"%.*ls [A]", static_cast<int>(tail - word), word);
    else _snwprintf_s(out, size, _TRUNCATE, L"%ls", word);
}

const wchar_t* RoleShort(Role r) noexcept {
    switch (r) {
    case Role::ground:        return EDF_TR(L"地面");
    case Role::heli:          return EDF_TR(L"直升机");
    case Role::fighter:       return EDF_TR(L"战机");
    case Role::strike:        return EDF_TR(L"攻击机");
    case Role::gunshipPilot:  return EDF_TR(L"炮舰驾驶");
    case Role::gunshipGunner: return EDF_TR(L"炮舰炮手");
    default:                  return L"?";
    }
}

void FrameBox(void* drawer, void* ctx, const combined_arms::Rect& r, float t, const float* rgba) noexcept {
    Seg(drawer, ctx, r.x0, r.y0, r.x1, r.y0, t, rgba);
    Seg(drawer, ctx, r.x1, r.y0, r.x1, r.y1, t, rgba);
    Seg(drawer, ctx, r.x1, r.y1, r.x0, r.y1, t, rgba);
    Seg(drawer, ctx, r.x0, r.y1, r.x0, r.y0, t, rgba);
}

void DrawDeployMinimap(void* drawer, void* ctx, Text* text, float width, float height, float s,
                       const CombinedArmsHudSnapshot& st, Line* lines, int* at) noexcept {
    const float z = hudscale::FitMap(s, width, height);
    HudRegionText region(text, s, z, lines, at);
    text = region.text;
    s = z;
    const MinimapLayout L = ComputeLayout(width, height, s, st.forwardField, st.wide);

    // Outer tactical modal panel
    Rect(drawer, ctx, L.panel.x0, L.panel.y0, L.panel.x1, L.panel.y1, kBgModal);
    FrameBox(drawer, ctx, L.panel, 2.0f * s, kCyan);

    Label(text, lines, at, L.panel.x0 + 20.0f * s, L.panel.y0 + 14.0f * s, 0, kTitleScale, kTitle,
          EDF_TR(L"选择出击编队"));
    Label(text, lines, at, L.panel.x1 - 20.0f * s, L.panel.y0 + 18.0f * s, 2, kLineScale * 0.92f, kCaMuted,
          st.pad ? Tr(Tx::deployPadHint) :
          st.online ? EDF_TR(L"点击地图节点或右侧卡片选择编队（1-6 键），全员确认后出击")
                    : EDF_TR(L"点击地图节点或右侧卡片选择编队（1-6 键），按 Enter / 点击确认出击"));

    // Tactical map canvas
    Rect(drawer, ctx, L.map.x0, L.map.y0, L.map.x1, L.map.y1, kBgMap);
    FrameBox(drawer, ctx, L.map, 1.5f * s, kTeal);

    // Subtle map grid (4x4)
    for (int i = 1; i < 4; ++i) {
        const float gx = L.map.x0 + (L.map.x1 - L.map.x0) * (static_cast<float>(i) * 0.25f);
        const float gy = L.map.y0 + (L.map.y1 - L.map.y0) * (static_cast<float>(i) * 0.25f);
        Seg(drawer, ctx, gx, L.map.y0, gx, L.map.y1, 1.0f * s, kHudDim);
        Seg(drawer, ctx, L.map.x0, gy, L.map.x1, gy, 1.0f * s, kHudDim);
    }

    // 1. Enemy Frontline zone (north plain)
    float ex0, ey0, ex1, ey1;
    WorldToMap(L.map, 1500.0f, 1550.0f, &ex0, &ey0, st.wide);
    WorldToMap(L.map, -1500.0f, 180.0f, &ex1, &ey1, st.wide);
    Rect(drawer, ctx, ex0, ey0, ex1, ey1, kEnemyZone);
    FrameBox(drawer, ctx, {ex0, ey0, ex1, ey1}, 1.5f * s, kDown);
    Label(text, lines, at, (ex0 + ex1) * 0.5f, ey0 + 10.0f * s, 1, kLineScale * 0.95f, kDown, EDF_TR(L"中央平原主战场（敌军推进方向）"));

    for (float lane : {-940.0f, 0.0f, 940.0f}) {
        float x, y, tx, ty;
        WorldToMap(L.map, lane, 340.0f, &x, &y, st.wide);
        WorldToMap(L.map, lane, 1130.0f, &tx, &ty, st.wide);
        Seg(drawer, ctx, x, y, tx, ty, 2.0f * s, kCyan);
        for (float side : {-1.0f, 1.0f})
            Seg(drawer, ctx, tx, ty, tx + side * 8.0f * s, ty + 12.0f * s, 2.0f * s, kCyan);
    }

    // 2. Forward Staging / FARP zone
    float fx0, fy0, fx1, fy1;
    WorldToMap(L.map, 320.0f, -300.0f, &fx0, &fy0, st.wide);
    WorldToMap(L.map, -260.0f, -480.0f, &fx1, &fy1, st.wide);
    Rect(drawer, ctx, fx0, fy0, fx1, fy1, kFarpZone);
    FrameBox(drawer, ctx, {fx0, fy0, fx1, fy1}, 1.5f * s, kGreen);
    Label(text, lines, at, (fx0 + fx1) * 0.5f, fy0 - 16.0f * s, 1, kLineScale * 0.88f, kGreen, EDF_TR(L"前线集结地 / FARP（地面部队 + 直升机）"));

    // 3. Rear Airfield & Runway
    float ax0, ay0, ax1, ay1;
    const bool field = st.forwardField;
    WorldToMap(L.map, field ? kApronMaxX : kAirfieldMaxX, field ? kApronMaxZ + Shift(st.wide) : kAirfieldMaxZ, &ax0, &ay0, st.wide);
    WorldToMap(L.map, field ? kApronMinX : kAirfieldMinX, field ? kApronMinZ + Shift(st.wide) : kAirfieldMinZ, &ax1, &ay1, st.wide);
    Rect(drawer, ctx, ax0, ay0, ax1, ay1, kAirZone);
    FrameBox(drawer, ctx, {ax0, ay0, ax1, ay1}, 1.5f * s, kCyan);
    float rx0, ry0, rx1, ry1;
    const float cx = field ? kStripX : kRunwayCenterX, cz = field ? kStripZ + Shift(st.wide) : kRunwayCenterZ;
    const float dx = field ? kStripWidth * .5f : kRunwayHalfLen;
    const float dz = field ? kStripLength * .5f : kRunwayHalfWid;
    WorldToMap(L.map, cx + dx, cz + dz, &rx0, &ry0, st.wide);
    WorldToMap(L.map, cx - dx, cz - dz, &rx1, &ry1, st.wide);
    Rect(drawer, ctx, rx0, ry0, rx1, ry1, kRunwayFill);
    if (field) {
        const float mx = (rx0 + rx1) * .5f;
        Seg(drawer, ctx, mx, ry0, mx, ry1, 1.6f * s, kCaWhite);
        Seg(drawer, ctx, rx0, ry0 + 9.0f*s, mx, ry0, 1.6f*s, kCaWhite);
        Seg(drawer, ctx, rx1, ry0 + 9.0f*s, mx, ry0, 1.6f*s, kCaWhite);
        Label(text, lines, at, rx1 + 8.0f*s, ry0, 0, kLineScale, kCyan, L"36");
    } else {
        Seg(drawer, ctx, rx0 + 8.0f * s, (ry0 + ry1) * 0.5f, rx1 - 8.0f * s, (ry0 + ry1) * 0.5f, 1.5f * s, kCaWhite);
    }
    Label(text, lines, at, (ax0 + ax1) * 0.5f, L.map.y1 - 26.0f * s, 1, kLineScale * 0.88f, kCyan, EDF_TR(L"前线机场（跑道起降 / 降落维修装填 / 搜救直升机）"));

    // Count players per role for live badges on map pins & cards
    int roleCounts[static_cast<int>(Role::count)]{};
    int readyCount = 0;
    for (int i = 0; i < st.roster.count; ++i) {
        const int r = static_cast<int>(st.roster.members[i].role);
        if (r >= 0 && r < static_cast<int>(Role::count)) ++roleCounts[r];
        if (st.roster.members[i].ready) ++readyCount;
    }

    // 4. Clickable role pins on the minimap
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        const Role r = static_cast<Role>(i);
        const bool picked = st.localRole == r;
        const float px = L.pinX[i], py = L.pinY[i];
        const auto pin = PinRect(L, i);
        const bool lit = st.hot == i;
        const float* col = picked ? kAmber : (IsAirRole(r) ? kCyan : kGreen);
        Rect(drawer, ctx, pin.x0, pin.y0, pin.x1, pin.y1,
             st.pressed == i ? kCardPressed : picked ? kCardSelected : lit ? kCardHover : kCardNormal);
        FrameBox(drawer, ctx, pin, picked || lit ? 2.5f * s : 1.5f * s, lit ? kCaWhite : col);
        if (roleCounts[i] > 0) {
            Label(text, lines, at, px, py - 8.0f * s, 1, kLineScale * 0.82f, col, L"%s(%d)", RoleShort(r), roleCounts[i]);
        } else {
            Label(text, lines, at, px, py - 8.0f * s, 1, kLineScale * 0.82f, col, L"%s", RoleShort(r));
        }
    }

    // 5. Right-hand role selection cards
    Label(text, lines, at, L.roleBtn[0].x0, L.map.y0 + 4.0f * s, 0, kLineScale * 0.92f, kTitle,
          st.online ? EDF_TR(L"选择出击编队（已就绪 %d / %d）") : EDF_TR(L"选择出击编队"),
          readyCount, st.roster.count > 0 ? st.roster.count : 1);

    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        const Role r = static_cast<Role>(i);
        const bool picked = st.localRole == r;
        const bool hover = st.hot == i;
        Rect(drawer, ctx, L.roleBtn[i].x0, L.roleBtn[i].y0, L.roleBtn[i].x1, L.roleBtn[i].y1,
             st.pressed == i ? kCardPressed : picked ? kCardSelected : (hover ? kCardHover : kCardNormal));
        FrameBox(drawer, ctx, L.roleBtn[i], hover ? 3.0f * s : picked ? 2.0f * s : 1.0f * s,
                 hover ? kCaWhite : picked ? kAmber : (IsAirRole(r) ? kCyan : kGreen));
        wchar_t title[96];
        Caption(RoleTitle(r), st.pad, title, _countof(title));
        Label(text, lines, at, L.roleBtn[i].x0 + 10.0f * s, L.roleBtn[i].y0 + 12.0f * s, 0, kLineScale * 0.88f,
              picked ? kAmber : kCaWhite, L"%ls", title);
        if (*at > 0) FitLine(text, lines[*at - 1], L.roleBtn[i].x0 + 10.0f * s, L.roleBtn[i].x1 - 10.0f * s);
        if (roleCounts[i] > 0) {
            Label(text, lines, at, L.roleBtn[i].x1 - 10.0f * s, L.roleBtn[i].y1 - 12.0f * s, 2, kLineScale * 0.80f,
                  kGreen, EDF_TR(L"%d 人已选"), roleCounts[i]);
            if (*at > 0) FitLine(text, lines[*at - 1], L.roleBtn[i].x0 + 10.0f * s, L.roleBtn[i].x1 - 10.0f * s);
        }
    }

    // 6. Ready / Deploy button (+ host Force Deploy in multiplayer)
    if (st.online && st.host) {
        const bool hoverForce = st.hot == kTargetForce;
        Rect(drawer, ctx, L.forceBtn.x0, L.forceBtn.y0, L.forceBtn.x1, L.forceBtn.y1,
             st.pressed == kTargetForce ? kCardPressed : hoverForce ? kCardHover : kCardNormal);
        FrameBox(drawer, ctx, L.forceBtn, hoverForce ? 3.0f * s : 1.5f * s, hoverForce ? kCaWhite : kAmber);
        wchar_t word[96];
        Caption(EDF_TR(L"房主立即出击 [Shift+Enter]"), st.pad, word, _countof(word));
        Label(text, lines, at, (L.forceBtn.x0 + L.forceBtn.x1) * 0.5f, L.forceBtn.y0 + 11.0f * s, 1, kLineScale * 0.86f,
              kAmber, L"%ls", word);
    }

    const bool hoverReady = st.hot == kTargetReady;
    Rect(drawer, ctx, L.readyBtn.x0, L.readyBtn.y0, L.readyBtn.x1, L.readyBtn.y1,
         st.pressed == kTargetReady ? kCardPressed : hoverReady ? kReadyHover : st.localReady ? kReadyOn : kReadyOff);
    FrameBox(drawer, ctx, L.readyBtn, hoverReady ? 3.5f * s : 2.0f * s, hoverReady ? kCaWhite : st.localReady ? kGreen : kTeal);
    wchar_t ready[96];
    Caption(st.online ? (st.localReady ? (st.linked ? EDF_TR(L"已就绪（点击取消）") : EDF_TR(L"已就绪，等待联机同步…")) : EDF_TR(L"确认就绪 [Enter]")) : EDF_TR(L"确认出击 [Enter]"),
            st.pad, ready, _countof(ready));
    Label(text, lines, at, (L.readyBtn.x0 + L.readyBtn.x1) * 0.5f, L.readyBtn.y0 + 13.0f * s, 1, kTitleScale * 0.92f,
          kCaWhite, L"%ls", ready);

    // Topmost, with a dark outline even over sky and active cards.
    if(st.cursorX>=0.f && st.cursorY>=0.f) {
        const float x=st.cursorX,y=st.cursorY;
        Tri(drawer,ctx,x+9*s,y+14*s,x,y,7*s,kBgMap);
        Tri(drawer,ctx,x+8*s,y+12*s,x+1*s,y+1*s,5*s,kCaWhite);
        Seg(drawer,ctx,x+7*s,y+10*s,x+13*s,y+20*s,3*s,kCaWhite);
    }
}

void DrawWorldWaypoint(void* drawer, void* ctx, Text* text, const float* vp, float width, float height, float s,
                       const float* worldPos, const float* playerPos, const float* rgba, const wchar_t* tag,
                       Line* lines, int* at) noexcept {
    float sx = 0.0f, sy = 0.0f, depth = 0.0f;
    if (!Project(vp, worldPos, width, height, &sx, &sy, &depth)) return;
    if (sx < 40.0f * s || sx > width - 40.0f * s || sy < 40.0f * s || sy > height - 40.0f * s) return;
    const float d = Dist2D(playerPos[0], playerPos[2], worldPos[0], worldPos[2]);
    const float r = 7.0f * s;
    Seg(drawer, ctx, sx, sy - r, sx + r, sy, 1.8f * s, rgba);
    Seg(drawer, ctx, sx + r, sy, sx, sy + r, 1.8f * s, rgba);
    Seg(drawer, ctx, sx, sy + r, sx - r, sy, 1.8f * s, rgba);
    Seg(drawer, ctx, sx - r, sy, sx, sy - r, 1.8f * s, rgba);
    Label(text, lines, at, sx, sy - 24.0f * s, 1, kLineScale * 0.85f, rgba, L"%s %.0fm", tag, d);
}

}  // namespace

void CombinedArmsHud(void* drawer, void* ctx, Text* text, const float* vp, float width, float height, float s,
                     Line* lines, int* at) noexcept {
    const float uiScale = hudscale::FitMap(s, width, height);
    combined_arms::PublishHudGeometry(width, height, uiScale);
    CombinedArmsHudSnapshot st{};
    if (!CombinedArmsHudState(&st)) return;

    if (st.deployOpen) {
        DrawDeployMinimap(drawer, ctx, text, width, height, s, st, lines, at);
        return;
    }

    // 1. World markers for Rear Airfield runway & Forward FARP when flying or stranded
    if (st.inAirVehicle || st.inHeli || (st.onFoot && st.alive)) {
        const float runwayPt[3]{st.forwardField ? kStripX : kRunwayCenterX, st.forwardField ? kFieldHeight+6 : 18.0f,
                                st.forwardField ? kStripZ + Shift(st.wide) : kRunwayCenterZ};
        DrawWorldWaypoint(drawer, ctx, text, vp, width, height, s, runwayPt, st.playerPos, kCyan,
                          EDF_TR(L"前线机场跑道"), lines, at);
        if (st.wide && st.inAirVehicle) {
            const float strip[3]{kStripX, kFieldHeight+6, kForwardZ};
            DrawWorldWaypoint(drawer, ctx, text, vp, width, height, s, strip, st.playerPos, kGreen, L"FUEL", lines, at);
        }
        if (st.inAirVehicle) {
            const auto& guide = st.guidance;
            Label(text, lines, at, width*.5f, height*.16f, 1, kLineScale, guide.lowFuel ? kAmber : kCyan,
                  L"%s  %s  %.0f m", guide.lowFuel ? L"RTB !" : L"◇", guide.shortStrip ? L"FUEL" : L"RWY", guide.distance);
        }
        if (st.inHeli || st.onFoot) {
            const float farpPt[3]{kFarpCenterX, 14.0f, kFarpCenterZ};
            DrawWorldWaypoint(drawer, ctx, text, vp, width, height, s, farpPt, st.playerPos, kGreen,
                              EDF_TR(L"前线 FARP"), lines, at);
        }
    }

    // 2. CSAR rescue helicopter world marker when active
    if (st.csarHeliAlive && st.csarPhase != CsarPhase::idle) {
        DrawWorldWaypoint(drawer, ctx, text, vp, width, height, s, st.csarHeliPos, st.playerPos, kAmber,
                          EDF_TR(L"搜救直升机"), lines, at);
    }

    // 3. Rearm & Repair progress bar (center-lower screen)
    if (st.rearmStatus == RearmStatus::working) {
        HudRegionText region(text, s, uiScale, lines, at);
        Text* rt = region.text;
        const float z = uiScale;
        const int first = *at;
        const float bh = 16.0f * z, pad = 10.0f * z;
        const float by = height * 0.72f;
        Label(rt, lines, at, width * 0.5f, by - 14.0f * z, 1, kLineScale, kCyan,
              st.fuelOnly ? L"FUEL %.0f%%" : st.rearmAtFarp ? EDF_TR(L"前线 FARP 维修与补给中... %.0f%%") : EDF_TR(L"前线机场装填与维修中... %.0f%%"),
              st.rearmProgress * 100.0f);
        if (*at > first) FitLine(rt, lines[first], 24.0f * z, width - 24.0f * z);
        const float tw = *at > first ? lines[first].w : 0.0f, th = *at > first ? lines[first].h : 20.0f * z;
        const float bw = std::fmin(width - 48.0f * z, std::fmax(320.0f * z, tw));
        const float bx = (width - bw) * 0.5f;
        if (*at > first) { lines[first].x = (width - lines[first].w) * 0.5f; lines[first].y = by - 6.0f * z - th; }
        Rect(drawer, ctx, bx - pad, by - 6.0f * z - th - pad, bx + bw + pad, by + bh + pad, kPanel);
        Bar(drawer, ctx, bx, by, bw, bh, st.rearmProgress, st.rearmProgress, kCyan, z);
    }

    // 4. FARP shuttle transfer progress bar / on-foot prompts
    if (st.farpTransferActive) {
        HudRegionText region(text, s, uiScale, lines, at);
        Text* rt = region.text;
        const float z = uiScale;
        const int first = *at;
        const float bh = 14.0f * z, pad = 10.0f * z;
        const float by = height * 0.78f;
        Label(rt, lines, at, width * 0.5f, by - 14.0f * z, 1, kLineScale, kGreen,
              EDF_TR(L"前线 FARP 转运回前线机场... %.0f%%"), st.farpTransferProgress * 100.0f);
        if (*at > first) FitLine(rt, lines[first], 24.0f * z, width - 24.0f * z);
        const float tw = *at > first ? lines[first].w : 0.0f, th = *at > first ? lines[first].h : 20.0f * z;
        const float bw = std::fmin(width - 48.0f * z, std::fmax(300.0f * z, tw));
        const float bx = (width - bw) * 0.5f;
        if (*at > first) { lines[first].x = (width - lines[first].w) * 0.5f; lines[first].y = by - 6.0f * z - th; }
        Rect(drawer, ctx, bx - pad, by - 6.0f * z - th - pad, bx + bw + pad, by + bh + pad, kPanel);
        Bar(drawer, ctx, bx, by, bw, bh, st.farpTransferProgress, st.farpTransferProgress, kGreen, z);
    } else if (st.alive && st.onFoot && !st.inAirfield) {
        const float py = height * 0.84f;
        if (st.inFarp) {
            Label(text, lines, at, width * 0.5f, py, 1, kLineScale * 0.92f, kGreen,
                  EDF_TR(L"[F8] 从前线 FARP 转运回前线机场   |   [F7] 呼叫搜救直升机"));
        } else if (st.csarPhase == CsarPhase::idle) {
            Label(text, lines, at, width * 0.5f, py, 1, kLineScale * 0.92f, kAmber,
                  EDF_TR(L"[F7] 呼叫搜救直升机接回机场（也可由队友直升机接应或前往前线 FARP）"));
        }
    }

    // 5. Transient status banner (top-center)
    if (st.banner[0] != 0) {
        Label(text, lines, at, width * 0.5f, height * 0.14f, 1, kTitleScale * 0.95f, kAmber, L"%s", st.banner);
    }
}

}  // namespace hudi
}  // namespace crew
