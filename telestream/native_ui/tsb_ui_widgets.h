/*
Somethinggram — 100% Native Qt/ANGLE TSB Main-UI Widgets (Upload Pill, Interactive
Animated Upload Queue Box, Docked Special Messages Panel, Inline Search & Filter
Controls, Somethinggram Version/Release Info Box).
100% Telegram Theme (st::*) compliant — zero hardcoded blue-grey colors.
*/
#pragma once

#include "ui/rp_widget.h"

#include <QtCore/QTimer>
#include <functional>
#include <vector>

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

void ShowTeleStreamUploadQueueBox(
	not_null<Window::SessionController*> controller);

void ShowSomethinggramVersionBox(
	not_null<Window::SessionController*> controller);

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
	QTimer _pollTimer;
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
		not_null<Window::SessionController*> controller,
		std::function<void(const QString &tag)> onJumpToTag);

	void refreshEntries();
	[[nodiscard]] int preferredHeight() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	struct RowItem {
		QString title;
		QString tag;
		QString chatTitle;
		uint64 chatId = 0;
		int64 messageId = 0;
	};

	QRect rectAddBtn() const;
	QRect rectCollapseBtn() const;
	QRect rectRowGotoBtn(int rowY) const;
	QRect rectRowDelBtn(int rowY) const;
	int rowAtY(int y) const;
	void updateDockHeight();
	void pollSpecialMessages();

	not_null<Window::SessionController*> _controller;
	std::function<void(const QString &tag)> _onJumpToTag;
	QTimer _pollTimer;
	uint64 _lastRevision = 0;
	std::vector<RowItem> _rows;
	bool _collapsed = false;
	int _scrollOffset = 0;
	int _hoverRow = -1;
	int _hoverRowBtn = 0; // 0=none, 1=goto, 2=del
	bool _hoverAdd = false;
	bool _hoverCollapse = false;
};

} // namespace Settings
