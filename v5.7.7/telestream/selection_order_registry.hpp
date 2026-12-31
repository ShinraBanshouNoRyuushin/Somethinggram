#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace TeleStream {

// ============================================================================
// SelectionOrderRegistry — Legacy C++ TSB Windows Explorer + Genshin Impact
// Profile Character Showcase Selection Order Manager (v5.7.6 #7 & #8)
//
// Semantics:
//   - Every selected message receives a 1-based slot index (1, 2, 3, ...).
//   - When an item at slot #k is deselected, slot #k becomes vacated (nullopt)
//     while all other selected items KEEP their existing slot numbers.
//   - When a new item is selected, it is assigned the LOWEST vacated slot #k
//     (exact Genshin Impact character showcase display selection behavior).
//   - Trailing vacated slots are trimmed when the highest-numbered item is
//     deselected.
//   - orderedKeys() yields selected keys strictly in slot order (#1, #2, ...).
// ============================================================================
class SelectionOrderRegistry {
public:
	static SelectionOrderRegistry &instance() {
		static SelectionOrderRegistry inst;
		return inst;
	}

	static uint64_t makeKey(uint64_t peerId, int64_t msgId) {
		return (peerId << 32) ^ (static_cast<uint64_t>(msgId) & 0xFFFFFFFFULL);
	}

	// Assigns the lowest vacated slot (or appends a new slot) and returns 1-based index.
	int select(uint64_t key) {
		std::lock_guard<std::mutex> lk(_mu);
		auto it = _keyToSlot.find(key);
		if (it != _keyToSlot.end()) {
			return it->second + 1;
		}
		int assignedIdx = -1;
		for (int i = 0; i < int(_slots.size()); ++i) {
			if (!_slots[i].has_value()) {
				assignedIdx = i;
				break;
			}
		}
		if (assignedIdx >= 0) {
			_slots[assignedIdx] = key;
		} else {
			assignedIdx = int(_slots.size());
			_slots.push_back(key);
		}
		_keyToSlot[key] = assignedIdx;
		return assignedIdx + 1;
	}

	// Vacates the item's slot (preserving all other items' slot numbers) and trims trailing empty slots.
	void deselect(uint64_t key) {
		std::lock_guard<std::mutex> lk(_mu);
		auto it = _keyToSlot.find(key);
		if (it == _keyToSlot.end()) {
			return;
		}
		const int idx = it->second;
		_keyToSlot.erase(it);
		if (idx >= 0 && idx < int(_slots.size())) {
			_slots[idx].reset();
		}
		while (!_slots.empty() && !_slots.back().has_value()) {
			_slots.pop_back();
		}
	}

	void clear() {
		std::lock_guard<std::mutex> lk(_mu);
		_slots.clear();
		_keyToSlot.clear();
		_anchorKey = 0;
	}

	// Returns 1-based selection slot index, or 0 if not selected.
	[[nodiscard]] int slotFor(uint64_t key) const {
		std::lock_guard<std::mutex> lk(_mu);
		auto it = _keyToSlot.find(key);
		return (it != _keyToSlot.end()) ? (it->second + 1) : 0;
	}

	[[nodiscard]] std::vector<uint64_t> orderedKeys() const {
		std::lock_guard<std::mutex> lk(_mu);
		std::vector<uint64_t> out;
		out.reserve(_keyToSlot.size());
		for (const auto &slot : _slots) {
			if (slot.has_value()) {
				out.push_back(*slot);
			}
		}
		return out;
	}

	[[nodiscard]] size_t count() const {
		std::lock_guard<std::mutex> lk(_mu);
		return _keyToSlot.size();
	}

	void setAnchor(uint64_t key) {
		std::lock_guard<std::mutex> lk(_mu);
		_anchorKey = key;
	}

	[[nodiscard]] uint64_t anchor() const {
		std::lock_guard<std::mutex> lk(_mu);
		return _anchorKey;
	}

private:
	SelectionOrderRegistry() = default;

	mutable std::mutex _mu;
	std::vector<std::optional<uint64_t>> _slots;
	std::unordered_map<uint64_t, int> _keyToSlot;
	uint64_t _anchorKey = 0;
};

} // namespace TeleStream
