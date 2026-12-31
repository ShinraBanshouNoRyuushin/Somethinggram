#pragma once

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "rpl/event_stream.h"
#include "rpl/producer.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

namespace TeleStream {

// ============================================================================
// SelectionOrderRegistry — Telegram Stock Foundation (base::flat_map /
// base::flat_set / rpl::event_stream) Selection Order Manager.
//
// Semantics (v5.7.6 #7/#8, v5.7.9 #141, v5.7.10 #158):
//   - Every selected message receives a 1-based slot index (1, 2, 3, ...).
//   - When an item at slot #k is deselected, slot #k becomes vacated (nullopt)
//     while all other selected items KEEP their existing slot numbers.
//   - When a new item is selected, it is assigned the LOWEST vacated slot #k.
//   - Trailing vacated slots are trimmed when the highest-numbered item is
//     deselected.
//   - Live drag-selection preview records `_dragPreviewOrder` in the EXACT
//     mouse drag direction (ascending OR descending).
//   - On mouse release (`commitDragPreview`), slots are committed in the EXACT
//     `_dragPreviewOrder` so descending drags (Ep 4 -> Ep 3 -> Ep 2 -> Ep 1)
//     keep Ep 4 = 1, Ep 3 = 2, Ep 2 = 3, Ep 1 = 4 without reversing (#158).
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

	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

	int select(uint64_t key) {
		int slot = 0;
		{
			std::lock_guard<std::mutex> lk(_mu);
			slot = selectLocked(key);
		}
		_changes.fire({});
		return slot;
	}

	void deselect(uint64_t key) {
		bool changed = false;
		{
			std::lock_guard<std::mutex> lk(_mu);
			changed = deselectLocked(key);
		}
		if (changed) {
			_changes.fire({});
		}
	}

	void clear() {
		{
			std::lock_guard<std::mutex> lk(_mu);
			_slots.clear();
			_keyToSlot.clear();
			_dragPreviewSlots.clear();
			_dragPreviewOrder.clear();
			_dragHiddenKeys.clear();
			_anchorKey = 0;
		}
		_changes.fire({});
	}

	// Live preview during mouse drag-selection, preserving exact drag direction.
	void setDragPreview(const std::vector<uint64_t> &orderedDragKeys, bool selecting) {
		{
			std::lock_guard<std::mutex> lk(_mu);
			_dragPreviewSlots.clear();
			_dragPreviewOrder.clear();
			_dragHiddenKeys.clear();
			if (!selecting) {
				_dragPreviewOrder = orderedDragKeys;
				for (uint64_t k : orderedDragKeys) {
					_dragHiddenKeys.emplace(k);
				}
			} else {
				// Simulate assigning lowest vacated slots without mutating committed _slots.
				std::vector<bool> occupied(_slots.size(), false);
				for (size_t i = 0; i < _slots.size(); ++i) {
					occupied[i] = _slots[i].has_value();
				}
				_dragPreviewOrder.reserve(orderedDragKeys.size());
				for (uint64_t k : orderedDragKeys) {
					if (_keyToSlot.contains(k) || _dragPreviewSlots.contains(k)) {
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
					_dragPreviewSlots.emplace(k, idx + 1);
					_dragPreviewOrder.push_back(k);
				}
			}
		}
		_changes.fire({});
	}

	// v5.7.10 (#158): Commit the live drag preview in exact drag-direction order
	// BEFORE upstream applyDragSelection() iterates _dragSelected in ascending FullMsgId order.
	std::vector<std::pair<uint64_t, int>> commitDragPreview(bool selecting) {
		std::vector<std::pair<uint64_t, int>> committed;
		{
			std::lock_guard<std::mutex> lk(_mu);
			if (selecting) {
				committed.reserve(_dragPreviewOrder.size());
				for (uint64_t k : _dragPreviewOrder) {
					const int slot = selectLocked(k);
					committed.emplace_back(k, slot);
				}
			} else {
				for (uint64_t k : _dragPreviewOrder) {
					deselectLocked(k);
				}
			}
			_dragPreviewSlots.clear();
			_dragPreviewOrder.clear();
			_dragHiddenKeys.clear();
		}
		_changes.fire({});
		return committed;
	}

	void clearDragPreview() {
		{
			std::lock_guard<std::mutex> lk(_mu);
			_dragPreviewSlots.clear();
			_dragPreviewOrder.clear();
			_dragHiddenKeys.clear();
		}
		_changes.fire({});
	}

	// Returns 1-based selection slot index (including live drag preview), or 0 if not selected.
	[[nodiscard]] int slotFor(uint64_t key) const {
		std::lock_guard<std::mutex> lk(_mu);
		if (_dragHiddenKeys.contains(key)) {
			return 0;
		}
		if (const auto it = _keyToSlot.find(key); it != _keyToSlot.end()) {
			return it->second + 1;
		}
		if (const auto pit = _dragPreviewSlots.find(key); pit != _dragPreviewSlots.end()) {
			return pit->second;
		}
		return 0;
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

	int selectLocked(uint64_t key) {
		if (const auto it = _keyToSlot.find(key); it != _keyToSlot.end()) {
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
		_keyToSlot.emplace(key, assignedIdx);
		return assignedIdx + 1;
	}

	bool deselectLocked(uint64_t key) {
		const auto it = _keyToSlot.find(key);
		if (it == _keyToSlot.end()) {
			return false;
		}
		const int idx = it->second;
		_keyToSlot.erase(it);
		if (idx >= 0 && idx < int(_slots.size())) {
			_slots[idx].reset();
		}
		while (!_slots.empty() && !_slots.back().has_value()) {
			_slots.pop_back();
		}
		return true;
	}

	mutable std::mutex _mu;
	std::vector<std::optional<uint64_t>> _slots;
	base::flat_map<uint64_t, int> _keyToSlot;
	base::flat_map<uint64_t, int> _dragPreviewSlots;
	std::vector<uint64_t> _dragPreviewOrder;
	base::flat_set<uint64_t> _dragHiddenKeys;
	uint64_t _anchorKey = 0;
	rpl::event_stream<> _changes;
};

} // namespace TeleStream
