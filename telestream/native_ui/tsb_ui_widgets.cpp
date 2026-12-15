/*
Somethinggram — 100% Native Qt TSB Main-UI Widgets Implementation.
Programmatic + visual 1:1 parity with Legacy TeleStreamBot (Uploads Pill,
Interactive Upload Queue Box, Docked Special Messages Panel, Search/Filter Strip).
*/
#include "settings/sections/tsb_ui_widgets.h"
#include "settings/sections/settings_telestream.h"

#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QCoreApplication>
#include <QtGui/QFont>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QLineEdit>
#include <QtGui/QFontMetrics>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QInputDialog>

#include <algorithm>
#include <cmath>
#include <string>

namespace Settings {
namespace {

[[nodiscard]] QString ToQ(const std::string &s) {
	return QString::fromUtf8(s.data(), int(s.size()));
}

constexpr int kHeaderH = 30;
constexpr int kRowH = 30;
constexpr int kMaxExpandedH = 196;

} // namespace

void ShowTeleStreamUploadQueueBox(
		not_null<Window::SessionController*> controller) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	rt.hub().log_module("INFO", "UI", "Opened native Somethinggram Upload Queue dialog.");
	rt.hub().trace("ui", "upload_queue_opened", {});

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Somethinggram Upload Queue"_q));
		box->setWidth(st::boxWideWidth);

		auto &runtime = ::TeleStream::TeleStreamRuntime::instance();
		const auto summary = runtime.uploadSummary();
		const auto items = runtime.snapshotUploadQueue();

		const auto headerText = QString(
			"Batch-of-8 32 MiB Fair-Share Pipeline (%1 slots)  |  "
			"Active: %2  |  Queued: %3  |  Done: %4  |  Failed: %5  |  Speed: %6 MB/s"
		).arg(runtime.maxConcurrentUploads())
		 .arg(summary.active_count)
		 .arg(summary.queued_count)
		 .arg(summary.completed_count)
		 .arg(summary.failed_count)
		 .arg(QString::number(summary.total_speed_mbps, 'f', 2));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(headerText),
			st::boxLabel));

		Ui::AddSkip(box->verticalLayout());
		Ui::AddDivider(box->verticalLayout());
		Ui::AddSkip(box->verticalLayout());

		if (items.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(u"Upload queue is currently idle.\n"
					"Send any file or video in any chat, or click 'Enqueue File' below — "
					"live MTProto upload progress, speed, and Batch-of-8 slots will appear here automatically."_q),
				st::boxLabel));
		} else {
			int shown = 0;
			for (auto it = items.rbegin(); it != items.rend() && shown < 24; ++it, ++shown) {
				const auto &u = *it;
				const int pct = (u.size_bytes > 0)
					? int(std::min<uint64_t>(100, (u.uploaded_bytes * 100) / u.size_bytes))
					: (u.status == "completed" ? 100 : 0);
				const auto badge = (u.status == "active")
					? QString("UPLOADING %1% (%2 MB/s)").arg(pct).arg(QString::number(u.speed_mbps, 'f', 2))
					: (u.status == "completed")
					? u"DONE 100%"_q
					: (u.status == "failed")
					? u"FAILED"_q
					: u"QUEUED"_q;
				const auto line = QString("#%1  %2\n%3  •  %4 / %5")
					.arg(u.id)
					.arg(ToQ(u.file_name))
					.arg(badge)
					.arg(ToQ(tsb::ConsoleHub::format_bytes(u.uploaded_bytes)))
					.arg(ToQ(tsb::ConsoleHub::format_bytes(u.size_bytes)));
				box->addRow(object_ptr<Ui::FlatLabel>(
					box,
					rpl::single(line),
					st::boxLabel));
				Ui::AddSkip(box->verticalLayout());
			}
		}

		Ui::AddDivider(box->verticalLayout());
		Ui::AddSkip(box->verticalLayout());

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Enqueue Local File to Queue..."_q),
			st::settingsButton,
			{ &st::menuIconLink }
		)->setClickedCallback([=] {
			const auto filePath = QFileDialog::getOpenFileName(
				nullptr,
				u"Select File to Enqueue in Somethinggram Upload Queue"_q);
			if (!filePath.isEmpty()) {
				::TeleStream::TeleStreamRuntime::instance().enqueueUploadFile(
					filePath.toUtf8().toStdString());
				box->closeBox();
				ShowTeleStreamUploadQueueBox(controller);
			}
		});

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Retry Failed Uploads"_q),
			st::settingsButton,
			{ &st::menuIconManage }
		)->setClickedCallback([=] {
			const auto n = ::TeleStream::TeleStreamRuntime::instance().retryFailedUploads();
			controller->showToast(QString("Re-queued %1 failed upload(s)").arg(n));
			box->closeBox();
			ShowTeleStreamUploadQueueBox(controller);
		});

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Open Somethinggram Engine Settings"_q),
			st::settingsButton,
			{ &st::menuIconPowerUsage }
		)->setClickedCallback([=] {
			box->closeBox();
			controller->showSettings(TeleStreamId());
		});

		box->addLeftButton(rpl::single(u"Clear Queue"_q), [=] {
			::TeleStream::TeleStreamRuntime::instance().clearUploadQueue();
			controller->showToast(u"Cleared Somethinggram Upload Queue"_q);
			box->closeBox();
		});
		box->addButton(rpl::single(u"Refresh"_q), [=] {
			box->closeBox();
			ShowTeleStreamUploadQueueBox(controller);
		});
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}));
}

// ============================================================================
// TsbUploadPillWidget (Chat Top Bar — exact Legacy TSB Uploads Pill)
// ============================================================================
TsbUploadPillWidget::TsbUploadPillWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Ui::RpWidget(parent)
, _controller(controller) {
	setFixedSize(224, 40);
	setCursor(style::cur_pointer);
	setAttribute(Qt::WA_Hover, true);
	pollRuntime();
	QObject::connect(&_pollTimer, &QTimer::timeout, this, [=] {
		pollRuntime();
	});
	_pollTimer.start(350);
}

void TsbUploadPillWidget::pollRuntime() {
	const auto s = ::TeleStream::TeleStreamRuntime::instance().uploadSummary();
	if (s.revision != _lastRevision) {
		_lastRevision = s.revision;
		_activeCount = int(s.active_count);
		_queuedCount = int(s.queued_count);
		_completedCount = int(s.completed_count);
		_failedCount = int(s.failed_count);
		_speedMbps = s.total_speed_mbps;
		update();
	}
}

void TsbUploadPillWidget::enterEventHook(QEnterEvent *e) {
	_hovered = true;
	update();
	Ui::RpWidget::enterEventHook(e);
}

void TsbUploadPillWidget::leaveEventHook(QEvent *e) {
	_hovered = false;
	update();
	Ui::RpWidget::leaveEventHook(e);
}

void TsbUploadPillWidget::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		ShowTeleStreamUploadQueueBox(_controller);
		e->accept();
		return;
	}
	Ui::RpWidget::mousePressEvent(e);
}

void TsbUploadPillWidget::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r(1.0, 1.0, width() - 2.0, height() - 2.0);
	const QColor bg = _hovered ? QColor(34, 42, 66, 235) : QColor(24, 30, 48, 220);
	const QColor border = (_activeCount > 0)
		? QColor(56, 189, 248, 220)
		: (_hovered ? QColor(129, 140, 248, 200) : QColor(71, 85, 118, 165));

	QPainterPath path;
	path.addRoundedRect(r, 8.0, 8.0);
	p.fillPath(path, bg);
	p.setPen(QPen(border, 1.1));
	p.drawPath(path);

	// Top row: status label + green done badge + red fail badge + left badge
	QFont fTop = font();
	fTop.setPixelSize(11);
	fTop.setBold(true);
	p.setFont(fTop);

	const QString statusStr = (_activeCount > 0)
		? QString("Uploads: %1 (%2M/s)").arg(_activeCount).arg(QString::number(_speedMbps, 'f', 1))
		: u"Uploads: Idle"_q;
	p.setPen(QColor(236, 242, 255));
	p.drawText(QRect(9, 4, 108, 17), Qt::AlignLeft | Qt::AlignVCenter, statusStr);

	// Badges on top right: ✔ N | ✖ M | K left
	QFont fBadge = font();
	fBadge.setPixelSize(10);
	fBadge.setBold(true);
	p.setFont(fBadge);

	const auto drawBadge = [&](int x, int w, const QColor &fill, const QColor &fg, const QString &txt) {
		QPainterPath bp;
		bp.addRoundedRect(QRectF(x, 5.0, w, 15.0), 4.0, 4.0);
		p.fillPath(bp, fill);
		p.setPen(fg);
		p.drawText(QRect(x, 5, w, 15), Qt::AlignCenter, txt);
	};

	const int leftCount = _activeCount + _queuedCount;
	drawBadge(115, 30, QColor(16, 85, 58, 210), QColor(74, 222, 128), QString("✓%1").arg(_completedCount));
	drawBadge(148, 28, QColor(102, 29, 42, 210), QColor(248, 113, 113), QString("✕%1").arg(_failedCount));
	drawBadge(179, 38, QColor(45, 55, 82, 215), QColor(191, 219, 254), QString("%1 left").arg(leftCount));

	// Subtitle row
	QFont fSub = font();
	fSub.setPixelSize(10);
	p.setFont(fSub);
	p.setPen(QColor(148, 163, 196));
	p.drawText(QRect(9, 21, width() - 18, 15), Qt::AlignLeft | Qt::AlignVCenter, u"Click to view upload queue"_q);
}

// ============================================================================
// TsbSearchFilterStrip (Top-Left Search Filter Bar — Aa | Type | Scope)
// ============================================================================
TsbSearchFilterStrip::TsbSearchFilterStrip(QWidget *parent)
: Ui::RpWidget(parent) {
	setFixedHeight(32);
	setMouseTracking(true);
	setCursor(style::cur_pointer);
}

void TsbSearchFilterStrip::setFilterChangedCallback(std::function<void()> cb) {
	_onChanged = std::move(cb);
}

QRect TsbSearchFilterStrip::rectCaseBtn() const {
	return QRect(8, 4, 34, 24);
}

QRect TsbSearchFilterStrip::rectTypeBtn() const {
	return QRect(48, 4, 68, 24);
}

QRect TsbSearchFilterStrip::rectScopeBtn() const {
	return QRect(122, 4, std::max(80, width() - 130), 24);
}

void TsbSearchFilterStrip::mouseMoveEvent(QMouseEvent *e) {
	const auto pt = e->pos();
	int next = -1;
	if (rectCaseBtn().contains(pt)) next = 0;
	else if (rectTypeBtn().contains(pt)) next = 1;
	else if (rectScopeBtn().contains(pt)) next = 2;
	if (next != _hoverIdx) {
		_hoverIdx = next;
		update();
	}
	Ui::RpWidget::mouseMoveEvent(e);
}

void TsbSearchFilterStrip::leaveEventHook(QEvent *e) {
	_hoverIdx = -1;
	update();
	Ui::RpWidget::leaveEventHook(e);
}

void TsbSearchFilterStrip::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		const auto pt = e->pos();
		bool changed = false;
		if (rectCaseBtn().contains(pt)) {
			_caseSensitive = !_caseSensitive;
			changed = true;
		} else if (rectTypeBtn().contains(pt)) {
			_typeIndex = (_typeIndex + 1) % 4;
			changed = true;
		} else if (rectScopeBtn().contains(pt)) {
			_scopeIndex = (_scopeIndex + 1) % 2;
			changed = true;
		}
		if (changed) {
			static const char *kTypes[] = { "All", "Media", "Text", "Other" };
			static const char *kScopes[] = { "Current Chat", "All Chats" };
			::TeleStream::SearchFilterState st;
			st.case_sensitive = _caseSensitive;
			st.type_filter = kTypes[_typeIndex];
			st.scope_filter = kScopes[_scopeIndex];
			::TeleStream::TeleStreamRuntime::instance().setSearchFilterState(st);
			update();
			if (_onChanged) _onChanged();
			e->accept();
			return;
		}
	}
	Ui::RpWidget::mousePressEvent(e);
}

void TsbSearchFilterStrip::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.fillRect(rect(), st::dialogsBg);

	QFont f = font();
	f.setPixelSize(11);
	f.setBold(true);
	p.setFont(f);

	const auto drawChip = [&](const QRect &r, const QString &txt, bool active, bool hovered) {
		QPainterPath path;
		path.addRoundedRect(QRectF(r), 5.0, 5.0);
		const QColor bg = active
			? QColor(59, 130, 246, 225)
			: (hovered ? QColor(42, 50, 74, 220) : QColor(28, 34, 52, 200));
		const QColor bd = active ? QColor(96, 165, 250, 240) : QColor(68, 80, 110, 160);
		p.fillPath(path, bg);
		p.setPen(QPen(bd, 1.0));
		p.drawPath(path);
		p.setPen(active ? QColor(255, 255, 255) : QColor(210, 220, 240));
		p.drawText(r.adjusted(6, 0, -6, 0), Qt::AlignCenter, txt);
	};

	static const char *kTypes[] = { "All ▾", "Media ▾", "Text ▾", "Other ▾" };
	static const char *kScopes[] = { "Filter: Current Chat ▾", "Filter: All Chats ▾" };

	drawChip(rectCaseBtn(), u"Aa"_q, _caseSensitive, _hoverIdx == 0);
	drawChip(rectTypeBtn(), QString::fromUtf8(kTypes[_typeIndex]), _typeIndex != 0, _hoverIdx == 1);
	drawChip(rectScopeBtn(), QString::fromUtf8(kScopes[_scopeIndex]), _scopeIndex != 0, _hoverIdx == 2);

	p.fillRect(0, height() - 1, width(), 1, st::shadowFg);
}

// ============================================================================
// TsbSpecialMessagesDock (Bottom-Left 📌 SPECIAL MESSAGES Panel)
// ============================================================================
TsbSpecialMessagesDock::TsbSpecialMessagesDock(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	std::function<void(const QString &tag)> onJumpToTag)
: Ui::RpWidget(parent)
, _controller(controller)
, _onJumpToTag(std::move(onJumpToTag)) {
	setMouseTracking(true);
	setCursor(style::cur_pointer);
	refreshEntries();
}

void TsbSpecialMessagesDock::refreshEntries() {
	_rows.clear();
	const auto entries = ::TeleStream::TeleStreamRuntime::instance().snapshotSpecialMessages();
	for (const auto &e : entries) {
		_rows.push_back({ ToQ(e.title), ToQ(e.tag) });
	}
	updateDockHeight();
	update();
}

int TsbSpecialMessagesDock::preferredHeight() const {
	if (_collapsed) {
		return kHeaderH;
	}
	if (_rows.empty()) {
		return kHeaderH + 34;
	}
	return std::min(kMaxExpandedH, kHeaderH + int(_rows.size()) * kRowH + 6);
}

void TsbSpecialMessagesDock::updateDockHeight() {
	const int h = preferredHeight();
	if (height() != h) {
		resize(width(), h);
	}
}

QRect TsbSpecialMessagesDock::rectCollapseBtn() const {
	return QRect(width() - 28, 3, 24, 24);
}

QRect TsbSpecialMessagesDock::rectAddBtn() const {
	return QRect(width() - 54, 3, 24, 24);
}

int TsbSpecialMessagesDock::rowAtY(int y) const {
	if (_collapsed || y < kHeaderH) return -1;
	const int idx = (y - kHeaderH + _scrollOffset) / kRowH;
	if (idx < 0 || idx >= int(_rows.size())) return -1;
	return idx;
}

void TsbSpecialMessagesDock::mouseMoveEvent(QMouseEvent *e) {
	const auto pt = e->pos();
	const bool hAdd = rectAddBtn().contains(pt);
	const bool hCol = rectCollapseBtn().contains(pt);
	const int hRow = rowAtY(pt.y());
	if (hAdd != _hoverAdd || hCol != _hoverCollapse || hRow != _hoverRow) {
		_hoverAdd = hAdd;
		_hoverCollapse = hCol;
		_hoverRow = hRow;
		update();
	}
	Ui::RpWidget::mouseMoveEvent(e);
}

void TsbSpecialMessagesDock::leaveEventHook(QEvent *e) {
	_hoverAdd = false;
	_hoverCollapse = false;
	_hoverRow = -1;
	update();
	Ui::RpWidget::leaveEventHook(e);
}

void TsbSpecialMessagesDock::wheelEvent(QWheelEvent *e) {
	if (!_collapsed && !_rows.empty()) {
		const int maxScroll = std::max(0, int(_rows.size()) * kRowH - (height() - kHeaderH));
		_scrollOffset = std::clamp(_scrollOffset - (e->angleDelta().y() / 4), 0, maxScroll);
		update();
		e->accept();
		return;
	}
	Ui::RpWidget::wheelEvent(e);
}

void TsbSpecialMessagesDock::mousePressEvent(QMouseEvent *e) {
	const auto pt = e->pos();
	if (e->button() == Qt::LeftButton) {
		if (rectCollapseBtn().contains(pt)) {
			_collapsed = !_collapsed;
			updateDockHeight();
			if (auto *p = parentWidget()) {
				QResizeEvent re(p->size(), p->size());
				QCoreApplication::sendEvent(p, &re);
			}
			update();
			e->accept();
			return;
		}
		if (rectAddBtn().contains(pt)) {
			bool ok1 = false;
			const auto title = QInputDialog::getText(
				nullptr,
				u"Add Special Message"_q,
				u"Title / Label (e.g. Fall 2026 Anime List):"_q,
				QLineEdit::Normal,
				QString(),
				&ok1).trimmed();
			if (ok1 && !title.isEmpty()) {
				bool ok2 = false;
				const auto tag = QInputDialog::getText(
					nullptr,
					u"Add Special Message Tag"_q,
					u"Tag / Search Token (e.g. #F2026AL_01):"_q,
					QLineEdit::Normal,
					u"#"_q,
					&ok2).trimmed();
				if (ok2 && !tag.isEmpty()) {
					::TeleStream::TeleStreamRuntime::instance().addSpecialMessage(
						title.toUtf8().toStdString(),
						tag.toUtf8().toStdString());
					refreshEntries();
					if (auto *p = parentWidget()) {
						QResizeEvent re(p->size(), p->size());
						QCoreApplication::sendEvent(p, &re);
					}
					_controller->showToast(u"Pinned Special Message: "_q + tag);
				}
			}
			e->accept();
			return;
		}
		const int idx = rowAtY(pt.y());
		if (idx >= 0 && idx < int(_rows.size())) {
			const auto tag = _rows[idx].tag.isEmpty() ? _rows[idx].title : _rows[idx].tag;
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"INFO", "UI", "Special Message clicked: " + tag.toUtf8().toStdString());
			::TeleStream::TeleStreamRuntime::instance().hub().trace(
				"ui", "special_message_jump", { {"index", idx + 1}, {"tag", tag.toUtf8().toStdString()} });
			if (_onJumpToTag) {
				_onJumpToTag(tag);
			}
			e->accept();
			return;
		}
	} else if (e->button() == Qt::RightButton) {
		const int idx = rowAtY(pt.y());
		if (idx >= 0 && idx < int(_rows.size())) {
			const auto removedTag = _rows[idx].tag;
			::TeleStream::TeleStreamRuntime::instance().removeSpecialMessage(size_t(idx));
			refreshEntries();
			if (auto *p = parentWidget()) {
				QResizeEvent re(p->size(), p->size());
				QCoreApplication::sendEvent(p, &re);
			}
			_controller->showToast(u"Removed Special Message: "_q + removedTag);
			e->accept();
			return;
		}
	}
	Ui::RpWidget::mousePressEvent(e);
}

void TsbSpecialMessagesDock::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	// Background + top divider
	p.fillRect(rect(), QColor(18, 22, 38, 245));
	p.fillRect(0, 0, width(), 1, QColor(71, 85, 118, 180));

	// Header bar: 📌 SPECIAL MESSAGES  [count]  [+] [▾]
	p.fillRect(0, 1, width(), kHeaderH - 1, QColor(24, 30, 50, 250));
	QFont fHead = font();
	fHead.setPixelSize(11);
	fHead.setBold(true);
	p.setFont(fHead);
	p.setPen(QColor(218, 228, 252));
	p.drawText(QRect(10, 1, width() - 100, kHeaderH), Qt::AlignLeft | Qt::AlignVCenter,
		QString("📌 SPECIAL MESSAGES  (%1)").arg(_rows.size()));

	const auto drawHeadBtn = [&](const QRect &r, const QString &txt, bool hov) {
		if (hov) {
			QPainterPath bp;
			bp.addRoundedRect(QRectF(r), 4.0, 4.0);
			p.fillPath(bp, QColor(59, 130, 246, 150));
		}
		p.setPen(QColor(220, 232, 255));
		p.drawText(r, Qt::AlignCenter, txt);
	};
	drawHeadBtn(rectAddBtn(), u"+"_q, _hoverAdd);
	drawHeadBtn(rectCollapseBtn(), _collapsed ? u"▸"_q : u"▾"_q, _hoverCollapse);

	if (_collapsed) return;

	p.setClipRect(QRect(0, kHeaderH, width(), height() - kHeaderH));
	if (_rows.empty()) {
		QFont fEmpty = font();
		fEmpty.setPixelSize(11);
		p.setFont(fEmpty);
		p.setPen(QColor(135, 150, 182));
		p.drawText(QRect(10, kHeaderH + 4, width() - 20, 24),
			Qt::AlignLeft | Qt::AlignVCenter,
			u"Click + to pin a Special Message #TAG (right-click to remove)"_q);
		return;
	}

	QFont fNum = font();
	fNum.setPixelSize(11);
	fNum.setBold(true);
	QFont fTitle = font();
	fTitle.setPixelSize(11);
	QFont fTag = font();
	fTag.setPixelSize(10);
	fTag.setBold(true);

	for (int i = 0; i < int(_rows.size()); ++i) {
		const int y = kHeaderH + i * kRowH - _scrollOffset;
		if (y + kRowH < kHeaderH || y > height()) continue;
		const QRect rowR(4, y + 2, width() - 8, kRowH - 4);
		if (i == _hoverRow) {
			QPainterPath rp;
			rp.addRoundedRect(QRectF(rowR), 5.0, 5.0);
			p.fillPath(rp, QColor(42, 54, 86, 210));
		}

		// Row index
		p.setFont(fNum);
		p.setPen(QColor(148, 163, 196));
		p.drawText(QRect(10, y, 22, kRowH), Qt::AlignLeft | Qt::AlignVCenter, QString::number(i + 1));

		// Right-aligned #TAG pill
		const QString &tag = _rows[i].tag;
		int tagW = 0;
		if (!tag.isEmpty()) {
			QFontMetrics fmTag(fTag);
			tagW = std::min(110, fmTag.horizontalAdvance(tag) + 12);
			const QRect tagR(width() - tagW - 10, y + 5, tagW, kRowH - 10);
			QPainterPath tp;
			tp.addRoundedRect(QRectF(tagR), 4.0, 4.0);
			p.fillPath(tp, QColor(30, 58, 110, 200));
			p.setFont(fTag);
			p.setPen(QColor(96, 165, 250));
			p.drawText(tagR.adjusted(4, 0, -4, 0), Qt::AlignCenter,
				fmTag.elidedText(tag, Qt::ElideRight, tagW - 8));
		}

		// Title
		p.setFont(fTitle);
		p.setPen(QColor(226, 232, 245));
		const int titleW = std::max(30, width() - 44 - tagW);
		QFontMetrics fmTitle(fTitle);
		p.drawText(QRect(32, y, titleW, kRowH), Qt::AlignLeft | Qt::AlignVCenter,
			fmTitle.elidedText(_rows[i].title, Qt::ElideRight, titleW));
	}
}

} // namespace Settings
