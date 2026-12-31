#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TeleStream {

// ============================================================================
// SelectionOrderRegistry — Legacy C++ TSB Windows Explorer + Genshin Impact
// Profile Character Showcase Selection Order Manager (v5.7.6 #7/#8, v5.7.9 #141)
//
// Semantics:
//   - Every selected message receives a 1-based slot index (1, 2, 3, ...).
//   - When an item at slot #k is deselected, slot #k becomes vacated (nullopt)
//     while all other selected items KEEP their existing slot numbers.
//   - When a new item is selected, it is assigned the LOWEST vacated slot #k.
//   - Trailing vacated slots are trimmed when the highest-numbered item is
//     deselected.
//   - v5.7.9 (#141): Live drag-selection preview assigns temporary 1-based
//     slots during mouse drag so order badges paint immediately while dragging.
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
		_dragPreviewSlots.clear();
		_dragHiddenKeys.clear();
		_anchorKey = 0;
	}

	// v5.7.9 (#141): Live preview during mouse drag-selection.
	void setDragPreview(const std::vector<uint64_t> &orderedDragKeys, bool selecting) {
		std::lock_guard<std::mutex> lk(_mu);
		_dragPreviewSlots.clear();
		_dragHiddenKeys.clear();
		if (!selecting) {
			for (uint64_t k : orderedDragKeys) {
				_dragHiddenKeys.insert(k);
			}
			return;
		}
		// Simulate assigning lowest vacated slots without mutating committed _slots.
		std::vector<bool> occupied(_slots.size(), false);
		for (size_t i = 0; i < _slots.size(); ++i) {
			occupied[i] = _slots[i].has_value();
		}
		for (uint64_t k : orderedDragKeys) {
			if (_keyToSlot.find(k) != _keyToSlot.end() || _dragPreviewSlots.find(k) != _dragPreviewSlots.end()) {
				continue;
			}
			int idx = -1;
			for (int i = 0; i < int(occupied.size()); ++i) {
				if (!occupied[i]) {
					idx = i;
					occupied[i] = true;
					break;
				}
			}
			if (idx < 0) {
				idx = int(occupied.size());
				occupied.push_back(true);
			}
			_dragPreviewSlots[k] = idx + 1;
		}
	}

	void clearDragPreview() {
		std::lock_guard<std::mutex> lk(_mu);
		_dragPreviewSlots.clear();
		_dragHiddenKeys.clear();
	}

	// Returns 1-based selection slot index (including live drag preview), or 0 if not selected.
	[[nodiscard]] int slotFor(uint64_t key) const {
		std::lock_guard<std::mutex> lk(_mu);
		if (_dragHiddenKeys.find(key) != _dragHiddenKeys.end()) {
			return 0;
		}
		auto it = _keyToSlot.find(key);
		if (it != _keyToSlot.end()) {
			return it->second + 1;
		}
		auto pit = _dragPreviewSlots.find(key);
		return (pit != _dragPreviewSlots.end()) ? pit->second : 0;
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
	std::unordered_map<uint64_t, int> _dragPreviewSlots;
	std::unordered_set<uint64_t> _dragHiddenKeys;
	uint64_t _anchorKey = 0;
};

} // namespace TeleStream
