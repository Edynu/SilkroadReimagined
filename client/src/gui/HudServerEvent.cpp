// The winter event's count gauge by the minimap (the 1.188 client's CNIFServerEvent from res_ui\nifserverevent.2dt;
// docs/re/81-winter-event.md section 8): its frame (interface\event\winter_count_wind.ddj), the snowflake (8), the gauge
// (464, winter_count_gage.ddj) filled by the mission's progress against its goal, "progress/goal" under it (586), and the
// X (9) that puts it away. The mission's name (SN_SERVER_EVENT_MISSION_<id>) is its tooltip. Shown while the snowflakes'
// mission runs, at the layout's place kept from the screen's right edge (244 in from it, 56 down: by the minimap).

#include <algorithm>
#include <cmath>
#include <format>

#include "gui/Hud.h"
#include "gui/HudWindows.h"

namespace sr::client {

namespace {

constexpr const char* kLayout = "res_ui\\nifserverevent.2dt";
constexpr int kWindow = 9005; // ours: an id no layout uses
constexpr int kGauge = 464, kCount = 586, kClose = 9;
constexpr float kFromRight = 1024.0f - 780.0f, kTop = 56.0f; // the layout's root, kept from the right edge

class GaugeWindow : public ui::Widget {
public:
    GaugeWindow(const assets::UiLayoutNode& node, HudContext& c) : Widget(node), c_(c) {}
    void Created(ui::Interface& ui) override {
        const auto* records = c_.layout2dt ? c_.layout2dt(kLayout) : nullptr;
        if (records == nullptr || records->empty()) return;
        const assets::Ui2dtRecord& root = records->front();
        frameArt_ = root.art;
        rect.w = root.rect.w;
        rect.h = root.rect.h;
        for (std::size_t i = 1; i < records->size(); ++i) Add(ui.Make(assets::Ui2dtNode((*records)[i], root.rect.x, root.rect.y)));
    }
    void Draw(ui::Frame& frame) override {
        if (!frameArt_.empty()) frame.paint.Image(frameArt_, ScreenRect(), {0, 0}, {1, 1}, ui::WithAlpha(ui::kWhite, Opacity()));
    }
    void Update(ui::Frame& frame) override {
        const HudContext::ServerEventGauge& s = c_.serverEvent;
        if (s.progress != progress_ || s.goal != goal_) {
            progress_ = s.progress;
            goal_ = s.goal;
            const float ratio = goal_ > 0 ? std::clamp(float(progress_) / float(goal_), 0.0f, 1.0f) : 0.0f;
            if (auto* gauge = ui::As<ui::Gauge>(Child(kGauge))) gauge->SetValue(ratio, true);
            if (ui::Widget* count = Child(kCount)) count->SetText(std::format("{}/{}", progress_, goal_));
        }
        const ui::Widget* over = frame.pointer.hovered;
        while (over != nullptr && over != this) over = over->parent();
        if (over == this && frame.pointer.hovered != Child(kClose)) {
            frame.interface.ShowTooltip(c_.Text(std::format("SN_SERVER_EVENT_MISSION_{}", s.mission)), ScreenRect());
        }
    }
    bool OnNotice(const ui::Notice& n) override {
        if (n.kind != ui::Notice::Kind::Clicked || n.source == nullptr || n.source->id() != kClose) return false;
        c_.serverEvent.closed = true;
        return true;
    }

private:
    HudContext& c_;
    std::string frameArt_;
    std::uint32_t progress_ = ~0u, goal_ = ~0u;
};

} // namespace

void RegisterServerEventWindow(ui::Interface& ui, HudContext& context) {
    ui.Register("CNIFServerEvent", [c = &context](const assets::UiLayoutNode& n) { return std::make_unique<GaugeWindow>(n, *c); });
}

void ServerEventWindow(HudContext& c) {
    ui::Interface* ui = c.hud != nullptr ? c.hud->interface() : nullptr;
    if (ui == nullptr) return;
    ui::Widget* w = nullptr;
    for (ui::Widget* any : ui->Windows()) {
        if (any->id() == kWindow) w = any;
    }
    if (!c.serverEvent.shown || c.serverEvent.closed) {
        if (w != nullptr) ui->Close(w);
        return;
    }
    if (w == nullptr) {
        assets::UiLayoutNode node;
        node.type = "CNIFServerEvent";
        node.id = kWindow;
        node.rect = {0.0f, 0.0f, 1.0f, 1.0f};
        w = ui->Open(node);
        if (w == nullptr) return;
    }
    w->rect.x = std::floor(ui->screen().x - kFromRight);
    w->rect.y = kTop;
    w->visible = true;
}

} // namespace sr::client
