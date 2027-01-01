/*
Somethinggram — 100% Native Qt/ANGLE TSB Main-UI Widgets (Upload Pill, Interactive
Animated Upload Queue Box, Vertically & Horizontally Scalable Special Messages Panel
with Full Wrapped Content & Per-Chat #TAG Search, Inline Search & Filter Controls,
On-Demand Cloud Media Streaming & Livestream Playlist Modal, Crash-Resume Helper,
Somethinggram Version/Release Info Box).
100% Telegram Theme (st::*) compliant — zero hardcoded blue-grey colors.
*/
#pragma once

#include "data/data_msg_id.h"
#include "ui/rp_widget.h"
#include "ui/abstract_button.h"

#include "base/flat_set.h"
#include "base/timer.h"
#include <functional>
#include <vector>
#include <unordered_set>

class DocumentData;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

void ShowTeleStreamUploadQueueBox(
	not_null<Window::SessionController*> controller);

void ShowSomethinggramVersionBox(
	not_null<Window::SessionController*> controller);

// Register local OR undownloaded cloud Telegram media for zero-download 127.0.0.1 Range streaming
[[nodiscard]] QString RegisterCloudStreamUrl(
	not_null<DocumentData*> document,
	FullMsgId originId);

QString ExtractSpecialMessageText(not_null<HistoryItem*> item);

// Native Telegram-themed Livestream Playlist Modal (matching TSB ensureLivestreamModal)
void ShowLivestreamPlaylistBox(
	not_null<Window::SessionController*> controller,
	const QString &playlistUrl,
	const QString &localPath,
	int itemCount,
	FullMsgId firstItemId = FullMsgId());

// Auto-resume interrupted uploads/downloads recorded in local transaction ledger after a crash
void ResumePendingSomethinggramTransactions(
	not_null<Main::Session*> session);

class TsbUploadPillWidget final : public Ui::RpWidget {
public:
	TsbUploadPillWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void enterEventHook(QEnterEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	void pollRuntime();

	not_null<Window::SessionController*> _controller;
	base::Timer _pollTimer;
	uint64 _lastRevision = 0;
	int _activeCount = 0;
	int _queuedCount = 0;
	int _completedCount = 0;
	int _failedCount = 0;
	double _speedMbps = 0.0;
	bool _hovered = false;
};

class TsbSearchFilterStrip final : public Ui::RpWidget {
public:
	explicit TsbSearchFilterStrip(QWidget *parent);

	void setFilterChangedCallback(std::function<void()> cb);
	[[nodiscard]] int preferredWidth() const { return 148; }

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	QRect rectCaseBtn() const;
	QRect rectTypeBtn() const;
	QRect rectScopeBtn() const;
	void notifyChanged();

	bool _caseSensitive = false;
	int _typeIndex = 0;  // 0=All, 1=Media, 2=Text, 3=Other
	int _scopeIndex = 0; // 0=Current Chat, 1=All Chats
	int _hoverIdx = -1;
	std::function<void()> _onChanged;
};

class TsbSpecialMessagesDock final : public Ui::RpWidget {
public:
	TsbSpecialMessagesDock(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	void refreshEntries();
	[[nodiscard]] int preferredHeight() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	struct RowItem {
		QString title;
		QString fullText;
		QString chatTitle;
		uint64 chatId = 0;
		int64 messageId = 0;
	};

	struct TagHitRect {
		QRect rect;
		QString tag;
		uint64 chatId = 0;
	};

	struct CardBtnHit {
		QRect rect;
		int rowIdx = -1;
		int btnType = 0; // 1=goto, 2=del
	};

	QRect rectResizer() const;
	QRect rectAddBtn() const;
	QRect rectCollapseBtn() const;
	void computeContentHeight();
	void updateDockHeight();
	void notifyParentRelayout();
	void pollSpecialMessages();
	void triggerPerChatTagSearch(uint64 chatId, const QString &tag);

	not_null<Window::SessionController*> _controller;
	base::Timer _pollTimer;
	uint64 _lastRevision = 0;
	std::vector<RowItem> _rows;
	std::vector<TagHitRect> _tagHits;
	std::vector<CardBtnHit> _btnHits;
	bool _collapsed = false;
	int _customHeight = 0; // 0 = auto, >0 = user-dragged height persisted to settings
	bool _resizing = false;
	bool _hoverResizer = false;
	base::flat_set<uint64_t> _hydrateRequested;
	int _resizeStartGlobalY = 0;
	int _resizeStartH = 0;
	int _scrollOffset = 0;
	int _contentHeight = 0;
	QPoint _hoverPos{ -1, -1 };
	bool _hoverAdd = false;
	bool _hoverCollapse = false;
};

// v5.7.12: Native Telegram floating Player launcher button positioned directly above the Proxy icon.
// Shows active accent color + numeric playlist badge when count > 0; monochrome/disabled-like color
// with hidden badge when count == 0, while remaining 100% clickable to spawn/focus the Player.
class SgFloatingPlayerButton final : public Ui::AbstractButton {
public:
	explicit SgFloatingPlayerButton(QWidget *parent);

protected:
	void paintEvent(QPaintEvent *e) override;

private:
	int _playlistCount = 0;
};

} // namespace Settings
