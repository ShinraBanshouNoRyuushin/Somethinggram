/*
Somethinggram — 100% Native Qt TSB Main-UI Widgets (Upload Pill, Upload Queue Box,
Docked Special Messages Panel, Top-Left Search & Filter Strip).
Zero HTML/JS/CSS/WebView — pure native Ui::RpWidget & Ui::GenericBox.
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

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	QRect rectCaseBtn() const;
	QRect rectTypeBtn() const;
	QRect rectScopeBtn() const;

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
	};

	QRect rectAddBtn() const;
	QRect rectCollapseBtn() const;
	int rowAtY(int y) const;
	void updateDockHeight();

	not_null<Window::SessionController*> _controller;
	std::function<void(const QString &tag)> _onJumpToTag;
	std::vector<RowItem> _rows;
	bool _collapsed = false;
	int _scrollOffset = 0;
	int _hoverRow = -1;
	bool _hoverAdd = false;
	bool _hoverCollapse = false;
};

} // namespace Settings
