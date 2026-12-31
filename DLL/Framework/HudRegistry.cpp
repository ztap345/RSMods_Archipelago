#include "HudRegistry.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <utility>

namespace Framework {
	struct HudRegistry::Impl {
		mutable std::mutex mutex;
		std::vector<HudElement> elements;
		std::optional<const IMod*> songPanelOwner;
		std::atomic<float> layoutAspect = 0.0f;

		std::vector<HudElement>::iterator Find(const IMod* owner, std::string_view id) {
			return std::find_if(elements.begin(), elements.end(),
				[&](const HudElement& e) { return e.owner == owner && e.id == id; });
		}
	};

	HudRegistry::HudRegistry() : impl(std::make_unique<Impl>()) {}
	HudRegistry::~HudRegistry() = default;

	void HudRegistry::Set(const IMod* owner, std::string_view id, HudPlacement placement, HudText snapshot) {
		std::lock_guard<std::mutex> lock(impl->mutex);

		auto it = impl->Find(owner, id);
		if (it == impl->elements.end()) {
			impl->elements.push_back(HudElement{ owner, std::string(id), placement.anchor,
				placement.order, std::move(snapshot), placement.panelSlot });
		}
		else {
			it->anchor = placement.anchor;
			it->order = placement.order;
			it->panelSlot = placement.panelSlot;
			it->snapshot = std::move(snapshot);
		}
	}

	void HudRegistry::SetSongPanel(const IMod* owner, bool enabled) {
		std::lock_guard<std::mutex> lock(impl->mutex);
		if (enabled)
			impl->songPanelOwner = owner;
		else if (impl->songPanelOwner == owner)
			impl->songPanelOwner.reset();
	}

	void HudRegistry::RemoveMod(const IMod* owner) {
		std::lock_guard<std::mutex> lock(impl->mutex);
		if (impl->songPanelOwner == owner)
			impl->songPanelOwner.reset();

		std::erase_if(impl->elements, [owner](const HudElement& e) { return e.owner == owner; });
	}

	std::vector<HudElement> HudRegistry::SnapshotVisible() const {
		std::lock_guard<std::mutex> lock(impl->mutex);

		std::vector<HudElement> out;
		out.reserve(impl->elements.size());
		for (const auto& element : impl->elements) {
			if (!element.snapshot.visible) continue;

			out.push_back(element);
			if (!impl->songPanelOwner)
				out.back().panelSlot = SongPanelSlot::None;
		}

		return out;
	}

	void HudRegistry::SetLayoutAspect(float aspect) {
		impl->layoutAspect.store(std::isfinite(aspect) && aspect > 0.0f ? aspect : 0.0f, std::memory_order_relaxed);
	}

	HudArea HudRegistry::LayoutArea(float displayWidth, float displayHeight) const {
		return CenteredArea(displayWidth, displayHeight, impl->layoutAspect.load(std::memory_order_relaxed));
	}

	HudArea CenteredArea(float displayWidth, float displayHeight, float aspect) {
		HudArea area{ 0.0f, 0.0f, displayWidth, displayHeight };
		if (!(aspect > 0.0f) || displayHeight <= 0.0f)
			return area;

		const float bandWidth = displayHeight * aspect;
		if (bandWidth >= displayWidth)
			return area;

		area.left = std::floor((displayWidth - bandWidth) * 0.5f);
		area.width = bandWidth;
		return area;
	}

	HudBand AnchorBand(HudAnchor anchor, const HudArea& area) {
		const float w = area.width;
		const float h = area.height;
		// Offsets truncate like the old hand-written overlays' LONG casts, so a full-display area lands
		// pixel-for-pixel where they always did.
		const auto x = [&](float offset) { return area.left + std::trunc(offset); };
		const auto y = [&](float offset) { return area.top + std::trunc(offset); };

		switch (anchor) {
		case HudAnchor::TopRight:
			return { x(w - w / 16.0f), x(w - w / 96.0f), y(h / 54.0f), HudAlign::Right };
		case HudAnchor::TopCenter:
			return { x(w / 2.0f - w / 38.4f), x(w / 2.0f + w / 38.4f), y(h / 54.0f), HudAlign::Center };
		case HudAnchor::TopTuning:
			return { x(w / 5.5f), x(w / 5.65f), y(h / 30.85f), HudAlign::Left };
		case HudAnchor::HighwayLeft:
			return { x(w / 5.5f), x(w / 5.75f), y(h / 1.75f), HudAlign::Left };
		case HudAnchor::MenuBanner:
			return { x(w / 3.87f), x(w / 4.0f), y(h / 30.85f), HudAlign::Left };
		case HudAnchor::BottomRight:
			return { x(w - w / 16.0f), x(w - w / 96.0f), 0.0f, HudAlign::Right, true, y(h - h / 54.0f) };
		case HudAnchor::MiddleLeft:
			return { x(w / 96.0f), x(w / 19.2f), y(h / 2.0f + h / 54.0f), HudAlign::Left };
		case HudAnchor::MiddleRight:
			return { x(w - w / 16.0f), x(w - w / 96.0f), y(h / 2.0f + h / 54.0f), HudAlign::Right };
		case HudAnchor::TopLeft:
		default:
			return { x(w / 96.0f), x(w / 19.2f), y(h / 54.0f), HudAlign::Left };
		}
	}

	SongPanelLayout LayoutSongPanel(float displayWidth, float displayHeight, SongPanelItems items) {
		auto& timer = items[static_cast<size_t>(SongPanelSlot::Timer)];
		auto& accuracy = items[static_cast<size_t>(SongPanelSlot::Accuracy)];
		auto& status = items[static_cast<size_t>(SongPanelSlot::Status)];
		auto& detail = items[static_cast<size_t>(SongPanelSlot::Detail)];
		const float scale = displayHeight / 1080.0f;
		const float metricGap = timer.width > 0 && accuracy.width > 0 ? 20.0f * scale : 0.0f;
		const float metricWidth = timer.width + metricGap + accuracy.width;
		const float metricHeight = (std::max)(timer.height, accuracy.height);
		const float dividerGap = metricHeight > 0 && status.height > 0 ? 16.0f * scale : 0.0f;
		const float detailGap = status.height > 0 && detail.height > 0 ? 4.0f * scale : 0.0f;
		const float width = (std::max)({ metricWidth, status.width, detail.width });
		if (width <= 0.0f) return {};

		const float height = metricHeight + dividerGap + status.height + detailGap + detail.height;
		const float right = displayWidth - 20.0f * scale;
		const float paddingX = 14.0f * scale;
		const float paddingY = 8.0f * scale;
		const float centerX = right - paddingX - width * 0.5f;
		const float top = (displayHeight - height) * 0.5f;
		const float radius = 8.0f * scale;
		const HudArea bounds{ right - width - 2.0f * paddingX, top - paddingY,
			width + 2.0f * paddingX, height + 2.0f * paddingY };

		timer.left = centerX - metricWidth * 0.5f;
		timer.top = top + (metricHeight - timer.height) * 0.5f;
		accuracy.left = timer.left + timer.width + metricGap;
		accuracy.top = top + (metricHeight - accuracy.height) * 0.5f;
		status.left = centerX - status.width * 0.5f;
		status.top = top + metricHeight + dividerGap;
		detail.left = centerX - detail.width * 0.5f;
		detail.top = status.top + status.height + detailGap;

		const float dividerY = dividerGap > 0.0f ? status.top - dividerGap * 0.5f : 0.0f;
		return { bounds, items, dividerY, radius };
	}

	HudRegistry& Hud() {
		static HudRegistry instance;
		return instance;
	}
}
