/*
Somethinggram — 100% Native Qt/ANGLE TSB Main-UI Widgets Implementation.
- 100% Telegram Theme (st::*) coloration across every graphical entity
- Animated, sectioned, interactive TSB Upload Queue Dialog (Active/Queued/Completed/Failed)
- Inline Search Bar Filter Controls (Aa | All ▾ | Filter ▾) with real Ui::PopupMenu dropdowns
- Live Functional Special Messages Dock (synced with right-click Pin to Sidebar + Go-to-Message + #TAG search)
- Somethinggram Version & Latest Releases Pop-Up Box
*/
#include "settings/sections/tsb_ui_widgets.h"
#include "settings/sections/settings_telestream.h"

#include "core/file_utilities.h"
#include "core/version.h"
#include "data/data_peer_id.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/section_widget.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_dialogs.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QCoreApplication>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QResizeEvent>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLineEdit>

#include <algorithm>
#include <cmath>
#include <string>

namespace Settings {
namespace {

[[nodiscard]] QString ToQ(const std::string &s) {
	return QString::fromUtf8(s.data(), int(s.size()));
}

[[nodiscard]] QColor WithAlpha(QColor c, int a) {
	c.setAlpha(std::clamp(a, 0, 255));
	return c;
}

[[nodiscard]] QString FormatEta(uint64_t remBytes, double speedMbps) {
	if (remBytes == 0 || speedMbps <= 0.05) {
		return u"--:--"_q;
	}
	const double sec = (double(remBytes) / (1024.0 * 1024.0)) / speedMbps;
	const int total = int(std::max(0.0, sec));
	const int h = total / 3600;
	const int m = (total % 3600) / 60;
	const int s = total % 60;
	if (h > 0) {
		return QString("%1h %2m").arg(h).arg(m, 2, 10, QChar('0'));
	}
	return QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
}

constexpr int kHeaderH = 30;
constexpr int kRowH = 32;
constexpr int kMaxExpandedH = 216;

// ============================================================================
// TsbUploadQueueCanvas — 100% TSB-faithful animated, sectioned Qt/ANGLE view
// ============================================================================
class TsbUploadQueueCanvas final : public Ui::RpWidget {
public:
	TsbUploadQueueCanvas(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Ui::RpWidget(parent)
	, _controller(controller) {
		setMinimumHeight(400);
		setMaximumHeight(460);
		setMouseTracking(true);
		refreshData();
		QObject::connect(&_timer, &QTimer::timeout, this, [=] {
			_animPhase = (_animPhase + 1) % 60;
			refreshData();
			update();
		});
		_timer.start(180);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QColor bgMain = st::windowBg->c;
		const QColor bgCard = st::windowBgOver->c;
		const QColor bgHover = st::windowBgRipple->c;
		const QColor fgMain = st::windowFg->c;
		const QColor fgSub = st::windowSubTextFg->c;
		const QColor accent = st::windowBgActive->c;
		const QColor accentFg = st::windowFgActive->c;
		const QColor accentTxt = st::windowActiveTextFg->c;
		const QColor errCol = st::attentionButtonFg->c;
		const QColor okCol = QColor(74, 222, 128);
		const QColor borderCol = WithAlpha(st::shadowFg->c, 180);

		p.fillRect(rect(), bgMain);

		// 1. Top KPI Dashboard Header (fixed, non-scrolling)
		const int kpiH = 66;
		const QRect kpiRect(12, 6, width() - 24, kpiH);
		{
			QPainterPath kp;
			kp.addRoundedRect(QRectF(kpiRect), 10.0, 10.0);
			p.fillPath(kp, bgCard);
			p.setPen(QPen(WithAlpha(accent, 90), 1.0));
			p.drawPath(kp);

			QFont fTitle = font();
			fTitle.setPixelSize(12);
			fTitle.setBold(true);
			p.setFont(fTitle);
			p.setPen(fgMain);
			const auto slotsStr = QString("Batch-of-%1 32 MiB Fair-Share Pipeline")
				.arg(::TeleStream::TeleStreamRuntime::instance().maxConcurrentUploads());
			p.drawText(QRect(kpiRect.left() + 12, kpiRect.top() + 8, kpiRect.width() - 180, 18),
				Qt::AlignLeft | Qt::AlignVCenter, slotsStr);

			// Live aggregate speed + ETA pill on top right
			QFont fSpeed = font();
			fSpeed.setPixelSize(11);
			fSpeed.setBold(true);
			p.setFont(fSpeed);
			const QString speedStr = (_summary.active_count > 0)
				? QString("%1 MB/s • ETA %2")
					.arg(QString::number(_summary.total_speed_mbps, 'f', 2))
					.arg(FormatEta(_summary.total_remaining_bytes, _summary.total_speed_mbps))
				: u"Idle • 0.00 MB/s"_q;
			p.setPen(accentTxt);
			p.drawText(QRect(kpiRect.right() - 185, kpiRect.top() + 8, 173, 18),
				Qt::AlignRight | Qt::AlignVCenter, speedStr);

			// 4 KPI pills row
			const int pillY = kpiRect.top() + 34;
			const int pillW = (kpiRect.width() - 24 - 18) / 4;
			const auto drawKpi = [&](int idx, const QString &lbl, int val, const QColor &col) {
				const QRect r(kpiRect.left() + 12 + idx * (pillW + 6), pillY, pillW, 24);
				QPainterPath bp;
				bp.addRoundedRect(QRectF(r), 6.0, 6.0);
				p.fillPath(bp, WithAlpha(col, 34));
				p.setPen(QPen(WithAlpha(col, 130), 1.0));
				p.drawPath(bp);
				p.setPen(col);
				p.drawText(r, Qt::AlignCenter, QString("%1: %2").arg(lbl).arg(val));
			};
			drawKpi(0, u"Active"_q, int(_summary.active_count), accentTxt);
			drawKpi(1, u"Queued"_q, int(_summary.queued_count), fgSub);
			drawKpi(2, u"Done"_q, int(_summary.completed_count), okCol);
			drawKpi(3, u"Failed"_q, int(_summary.failed_count), errCol);
		}

		// 2. Scrollable Sectioned List Area
		const QRect listArea(0, kpiH + 14, width(), height() - (kpiH + 14));
		p.save();
		p.setClipRect(listArea);

		_hitTargets.clear();
		_secHeaders.clear();

		if (_items.empty()) {
			QFont fEmpty = font();
			fEmpty.setPixelSize(13);
			p.setFont(fEmpty);
			p.setPen(fgSub);
			p.drawText(listArea.adjusted(24, 24, -24, -24),
				Qt::AlignCenter | Qt::TextWordWrap,
				u"Upload queue is currently idle.\n\n"
				"Send any files or videos in any Somethinggram chat (up to 8 files upload simultaneously via Fair-Share round-robin), "
				"or click 'Enqueue File' below to stage local media."_q);
			p.restore();
			return;
		}

		int y = listArea.top() + 4 - _scrollOffset;

		const auto drawSection = [&](int secIdx, const QString &title, const QColor &badgeCol,
				const std::vector<::TeleStream::UploadQueueItem> &rows) {
			if (rows.empty()) return;

			// Section header bar (clickable collapse/expand)
			const QRect hdrR(12, y, width() - 24, 26);
			_secHeaders.push_back({ secIdx, hdrR });
			QPainterPath hp;
			hp.addRoundedRect(QRectF(hdrR), 6.0, 6.0);
			p.fillPath(hp, WithAlpha(badgeCol, 28));
			p.setPen(QPen(WithAlpha(badgeCol, 90), 1.0));
			p.drawPath(hp);

			QFont fSec = font();
			fSec.setPixelSize(11);
			fSec.setBold(true);
			p.setFont(fSec);
			p.setPen(badgeCol);
			const QString arrow = _collapsed[secIdx] ? u"▸ "_q : u"▾ "_q;
			p.drawText(hdrR.adjusted(10, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter,
				QString("%1%2 (%3)").arg(arrow, title).arg(rows.size()));
			y += 32;

			if (_collapsed[secIdx]) return;

			for (const auto &u : rows) {
				const int cardH = (u.status == "active") ? 68 : 54;
				const QRect cardR(12, y, width() - 24, cardH);

				if (cardR.bottom() >= listArea.top() && cardR.top() <= listArea.bottom()) {
					const bool hov = cardR.contains(_hoverPos);
					QPainterPath cp;
					cp.addRoundedRect(QRectF(cardR), 8.0, 8.0);
					p.fillPath(cp, hov ? bgHover : bgCard);
					p.setPen(QPen(hov ? WithAlpha(accent, 140) : borderCol, 1.0));
					p.drawPath(cp);

					// Left color accent bar
					QPainterPath barP;
					barP.addRoundedRect(QRectF(cardR.left() + 1, cardR.top() + 6, 3.5, cardR.height() - 12), 2.0, 2.0);
					p.fillPath(barP, badgeCol);

					// Action buttons on right
					int rightBound = cardR.right() - 10;
					const auto drawActBtn = [&](const QString &sym, const QColor &col, int actionType) {
						const QRect br(rightBound - 24, cardR.top() + 8, 24, 22);
						rightBound -= 28;
						const bool bHov = br.contains(_hoverPos);
						QPainterPath bp;
						bp.addRoundedRect(QRectF(br), 5.0, 5.0);
						p.fillPath(bp, WithAlpha(col, bHov ? 110 : 40));
						p.setPen(bHov ? fgMain : col);
						QFont fBtn = font();
						fBtn.setPixelSize(11);
						fBtn.setBold(true);
						p.setFont(fBtn);
						p.drawText(br, Qt::AlignCenter, sym);
						_hitTargets.push_back({ br, u.id, actionType });
					};

					if (u.status == "active" || u.status == "queued") {
						drawActBtn(u"✕"_q, errCol, 1); // 1 = Cancel
					} else if (u.status == "failed") {
						drawActBtn(u"✕"_q, fgSub, 2); // 2 = Dismiss
						drawActBtn(u"↻"_q, accentTxt, 3); // 3 = Retry
					} else {
						drawActBtn(u"✕"_q, fgSub, 2); // 2 = Dismiss
					}

					// Filename
					QFont fName = font();
					fName.setPixelSize(12);
					fName.setBold(true);
					p.setFont(fName);
					p.setPen(fgMain);
					const int nameW = std::max(60, rightBound - (cardR.left() + 14));
					QFontMetrics fmName(fName);
					const QString dispName = QString("#%1  %2").arg(u.id).arg(ToQ(u.file_name));
					p.drawText(QRect(cardR.left() + 14, cardR.top() + 7, nameW, 18),
						Qt::AlignLeft | Qt::AlignVCenter,
						fmName.elidedText(dispName, Qt::ElideMiddle, nameW));

					// Metadata line
					const int pct = (u.size_bytes > 0)
						? int(std::min<uint64_t>(100, (u.uploaded_bytes * 100) / u.size_bytes))
						: (u.status == "completed" ? 100 : 0);

					QFont fMeta = font();
					fMeta.setPixelSize(10);
					p.setFont(fMeta);
					p.setPen(fgSub);

					QString metaStr;
					if (u.status == "active") {
						const uint64_t rem = (u.size_bytes > u.uploaded_bytes) ? (u.size_bytes - u.uploaded_bytes) : 0;
						metaStr = QString("%1%  •  %2 / %3  •  %4 MB/s  •  ETA %5")
							.arg(pct)
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.uploaded_bytes)))
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.size_bytes)))
							.arg(QString::number(u.speed_mbps, 'f', 2))
							.arg(FormatEta(rem, u.speed_mbps));
					} else if (u.status == "queued") {
						metaStr = QString("QUEUED  •  %1  •  Waiting for Batch-of-8 slot")
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.size_bytes)));
					} else if (u.status == "completed") {
						metaStr = QString("DONE 100%  •  %1")
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.size_bytes)));
					} else {
						const QString reason = u.error_reason.empty() ? u"error"_q : ToQ(u.error_reason);
						metaStr = QString("FAILED (%1)  •  %2 / %3")
							.arg(reason)
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.uploaded_bytes)))
							.arg(ToQ(tsb::ConsoleHub::format_bytes(u.size_bytes)));
					}
					p.drawText(QRect(cardR.left() + 14, cardR.top() + 28, cardR.width() - 26, 16),
						Qt::AlignLeft | Qt::AlignVCenter, metaStr);

					// Animated Progress Bar for active items
					if (u.status == "active") {
						const QRectF barBg(cardR.left() + 14, cardR.top() + 49, cardR.width() - 28, 9.0);
						QPainterPath bgPath;
						bgPath.addRoundedRect(barBg, 4.5, 4.5);
						p.fillPath(bgPath, WithAlpha(fgSub, 45));

						const double frac = (u.size_bytes > 0)
							? std::clamp(double(u.uploaded_bytes) / double(u.size_bytes), 0.02, 1.0)
							: 0.05;
						const QRectF fillR(barBg.left(), barBg.top(), barBg.width() * frac, barBg.height());
						QPainterPath fillPath;
						fillPath.addRoundedRect(fillR, 4.5, 4.5);

						QLinearGradient grad(fillR.left(), 0, fillR.right(), 0);
						const double shim = double(_animPhase) / 60.0;
						grad.setColorAt(0.0, accent);
						grad.setColorAt(std::clamp(shim, 0.05, 0.95), accent.lighter(135));
						grad.setColorAt(1.0, accent);
						p.fillPath(fillPath, grad);
					}
				}
				y += cardH + 6;
			}
			y += 6;
		};

		std::vector<::TeleStream::UploadQueueItem> vActive, vQueued, vDone, vFailed;
		for (auto it = _items.rbegin(); it != _items.rend(); ++it) {
			if (it->status == "active") vActive.push_back(*it);
			else if (it->status == "queued") vQueued.push_back(*it);
			else if (it->status == "completed") vDone.push_back(*it);
			else vFailed.push_back(*it);
		}

		drawSection(0, u"ACTIVE UPLOADS"_q, accentTxt, vActive);
		drawSection(1, u"QUEUED"_q, fgSub, vQueued);
		drawSection(2, u"COMPLETED"_q, okCol, vDone);
		drawSection(3, u"FAILED / CANCELLED"_q, errCol, vFailed);

		_contentHeight = (y + _scrollOffset) - listArea.top() + 12;
		const int maxScroll = std::max(0, _contentHeight - listArea.height());
		if (_scrollOffset > maxScroll) _scrollOffset = maxScroll;

		// Subtle scrollbar indicator
		if (maxScroll > 0) {
			const double ratio = double(listArea.height()) / double(_contentHeight);
			const int thumbH = std::max(24, int(listArea.height() * ratio));
			const int thumbY = listArea.top() + int((double(_scrollOffset) / double(maxScroll)) * (listArea.height() - thumbH));
			QPainterPath sp;
			sp.addRoundedRect(QRectF(width() - 6, thumbY, 4, thumbH), 2.0, 2.0);
			p.fillPath(sp, WithAlpha(fgSub, 110));
		}

		p.restore();
		Q_UNUSED(accentFg);
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		_hoverPos = e->pos();
		bool overClickable = false;
		for (const auto &h : _hitTargets) {
			if (h.rect.contains(_hoverPos)) { overClickable = true; break; }
		}
		if (!overClickable) {
			for (const auto &s : _secHeaders) {
				if (s.rect.contains(_hoverPos)) { overClickable = true; break; }
			}
		}
		setCursor(overClickable ? style::cur_pointer : style::cur_default);
		update();
		Ui::RpWidget::mouseMoveEvent(e);
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			const QPoint pt = e->pos();
			for (const auto &s : _secHeaders) {
				if (s.rect.contains(pt)) {
					_collapsed[s.secIdx] = !_collapsed[s.secIdx];
					update();
					e->accept();
					return;
				}
			}
			for (const auto &h : _hitTargets) {
				if (h.rect.contains(pt)) {
					auto &rt = ::TeleStream::TeleStreamRuntime::instance();
					if (h.action == 1) {
						rt.cancelUploadItem(h.id);
						_controller->showToast(QString("Cancelled upload #%1").arg(h.id));
					} else if (h.action == 2) {
						rt.dismissUploadItem(h.id);
					} else if (h.action == 3) {
						rt.retryUploadItem(h.id);
						_controller->showToast(QString("Re-queued upload #%1").arg(h.id));
					}
					refreshData();
					update();
					e->accept();
					return;
				}
			}
		}
		Ui::RpWidget::mousePressEvent(e);
	}

	void wheelEvent(QWheelEvent *e) override {
		const int viewH = std::max(100, height() - 80);
		const int maxScroll = std::max(0, _contentHeight - viewH);
		_scrollOffset = std::clamp(_scrollOffset - (e->angleDelta().y() / 3), 0, maxScroll);
		update();
		e->accept();
	}

private:
	struct HitTarget {
		QRect rect;
		uint64_t id = 0;
		int action = 0;
	};
	struct SecHeader {
		int secIdx = 0;
		QRect rect;
	};

	void refreshData() {
		auto &rt = ::TeleStream::TeleStreamRuntime::instance();
		const auto s = rt.uploadSummary();
		if (s.revision != _lastRevision || _items.empty()) {
			_lastRevision = s.revision;
			_summary = s;
			_items = rt.snapshotUploadQueue();
		}
	}

	not_null<Window::SessionController*> _controller;
	QTimer _timer;
	uint64_t _lastRevision = 0;
	::TeleStream::UploadSummary _summary{};
	std::vector<::TeleStream::UploadQueueItem> _items;
	std::vector<HitTarget> _hitTargets;
	std::vector<SecHeader> _secHeaders;
	bool _collapsed[4] = { false, false, false, false };
	int _scrollOffset = 0;
	int _contentHeight = 0;
	int _animPhase = 0;
	QPoint _hoverPos{ -1, -1 };
};

} // namespace

// ============================================================================
// ShowTeleStreamUploadQueueBox — Native TSB Upload Queue Dialog
// ============================================================================
void ShowTeleStreamUploadQueueBox(
		not_null<Window::SessionController*> controller) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	rt.hub().log_module("INFO", "UI", "Opened native Somethinggram Upload Queue dialog (Qt/ANGLE themed).");
	rt.hub().trace("ui", "upload_queue_opened", {});

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Somethinggram Upload Queue"_q));
		box->setWidth(520);

		box->addRow(
			object_ptr<TsbUploadQueueCanvas>(box, controller),
			QMargins(0, 0, 0, 4));

		Ui::AddDivider(box->verticalLayout());

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Enqueue Local File to Batch-of-8 Queue..."_q),
			st::settingsButton,
			{ &st::menuIconAdd }
		)->setClickedCallback([=] {
			const auto filePath = QFileDialog::getOpenFileName(
				nullptr,
				u"Select File to Enqueue in Somethinggram Upload Queue"_q);
			if (!filePath.isEmpty()) {
				::TeleStream::TeleStreamRuntime::instance().enqueueUploadFile(
					filePath.toUtf8().toStdString());
			}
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

		box->addLeftButton(rpl::single(u"Clear Done"_q), [=] {
			const auto n = ::TeleStream::TeleStreamRuntime::instance().clearCompletedUploads();
			controller->showToast(QString("Cleared %1 completed/failed item(s)").arg(n));
		});
		box->addLeftButton(rpl::single(u"Clear All"_q), [=] {
			::TeleStream::TeleStreamRuntime::instance().clearUploadQueue();
			controller->showToast(u"Cleared Somethinggram Upload Queue"_q);
		});
		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}));
}

// ============================================================================
// ShowSomethinggramVersionBox — Version & Latest Releases Pop-Up Box
// ============================================================================
void ShowSomethinggramVersionBox(
		not_null<Window::SessionController*> controller) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	rt.hub().log_module("INFO", "UI", "Opened Somethinggram Version & Releases pop-up box.");
	rt.hub().trace("ui", "version_box_opened", {});

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(QString("Somethinggram v%1").arg(QLatin1String(::TeleStream::kVersionString))));
		box->setWidth(st::boxWideWidth);

		const auto verText = QString(
			"Somethinggram Version: v%1\n"
			"Telegram Desktop Core: %2 x64 (upstream %3)\n"
			"Session Device Identity: Somethinggram Core Control\n\n"
			"Included Engine Features:\n"
			"• Batch-of-8 32 MiB Fair-Share Round-Robin MTProto Uploader\n"
			"• Animated Native Qt/ANGLE Upload Queue & Top-Bar Uploads Pill\n"
			"• Inline Search Bar Filter Controls (Aa, Type, Scope)\n"
			"• Live Docked Special Messages Sidebar & Right-Click Parity\n"
			"• Zero-Trust 127.0.0.1 HTTP Range Streaming & M3U8 Playlists\n"
			"• Centralized logs/ TRACE Telemetry Engine"
		).arg(QLatin1String(::TeleStream::kVersionString))
		 .arg(QLatin1String(AppVersionStr))
		 .arg(QLatin1String(::TeleStream::kUpstreamTag));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(verText),
			st::boxLabel));

		Ui::AddSkip(box->verticalLayout());
		Ui::AddDivider(box->verticalLayout());
		Ui::AddSkip(box->verticalLayout());

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Open Latest Releases on GitHub"_q),
			st::settingsButton,
			{ &st::menuIconLink }
		)->setClickedCallback([=] {
			File::OpenUrl(u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram/releases/latest"_q);
		});

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Open Somethinggram GitHub Repository"_q),
			st::settingsButton,
			{ &st::menuIconShare }
		)->setClickedCallback([=] {
			File::OpenUrl(u"https://github.com/ShinraBanshouNoRyuushin/Somethinggram"_q);
		});

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}));
}

// ============================================================================
// TsbUploadPillWidget — 100% Telegram-Themed Top-Bar Uploads Pill
// ============================================================================
TsbUploadPillWidget::TsbUploadPillWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Ui::RpWidget(parent)
, _controller(controller) {
	setFixedSize(228, 40);
	setCursor(style::cur_pointer);
	setAttribute(Qt::WA_Hover, true);
	pollRuntime();
	QObject::connect(&_pollTimer, &QTimer::timeout, this, [=] {
		pollRuntime();
	});
	_pollTimer.start(300);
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

	const QColor bg = _hovered ? st::windowBgOver->c : st::filterInputInactiveBg->c;
	const QColor accent = st::windowBgActive->c;
	const QColor border = (_activeCount > 0)
		? WithAlpha(accent, 220)
		: (_hovered ? WithAlpha(accent, 140) : WithAlpha(st::shadowFg->c, 180));

	const QRectF r(1.0, 1.0, width() - 2.0, height() - 2.0);
	QPainterPath path;
	path.addRoundedRect(r, 8.0, 8.0);
	p.fillPath(path, bg);
	p.setPen(QPen(border, 1.1));
	p.drawPath(path);

	QFont fTop = font();
	fTop.setPixelSize(11);
	fTop.setBold(true);
	p.setFont(fTop);

	const QString statusStr = (_activeCount > 0)
		? QString("Uploads: %1 (%2M/s)").arg(_activeCount).arg(QString::number(_speedMbps, 'f', 1))
		: u"Uploads: Idle"_q;
	p.setPen(st::windowFg->c);
	p.drawText(QRect(9, 4, 110, 17), Qt::AlignLeft | Qt::AlignVCenter, statusStr);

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
	const QColor okCol(74, 222, 128);
	const QColor errCol = st::attentionButtonFg->c;
	drawBadge(117, 30, WithAlpha(okCol, 45), okCol, QString("✓%1").arg(_completedCount));
	drawBadge(150, 28, WithAlpha(errCol, 50), errCol, QString("✕%1").arg(_failedCount));
	drawBadge(181, 40, WithAlpha(accent, 38), st::windowActiveTextFg->c, QString("%1 left").arg(leftCount));

	QFont fSub = font();
	fSub.setPixelSize(10);
	p.setFont(fSub);
	p.setPen(st::windowSubTextFg->c);
	p.drawText(QRect(9, 21, width() - 18, 15), Qt::AlignLeft | Qt::AlignVCenter, u"Click to view upload queue"_q);
}

// ============================================================================
// TsbSearchFilterStrip — Inline Search Bar Filter Controls (Aa | All ▾ | Filter ▾)
// Colored identically to Telegram's search bar (filterInputInactiveBg / windowBgActive)
// ============================================================================
TsbSearchFilterStrip::TsbSearchFilterStrip(QWidget *parent)
: Ui::RpWidget(parent) {
	setFixedSize(preferredWidth(), 32);
	setMouseTracking(true);
	setCursor(style::cur_pointer);
}

void TsbSearchFilterStrip::setFilterChangedCallback(std::function<void()> cb) {
	_onChanged = std::move(cb);
}

QRect TsbSearchFilterStrip::rectCaseBtn() const {
	return QRect(2, 3, 28, height() - 6);
}

QRect TsbSearchFilterStrip::rectTypeBtn() const {
	return QRect(34, 3, 50, height() - 6);
}

QRect TsbSearchFilterStrip::rectScopeBtn() const {
	return QRect(88, 3, std::max(54, width() - 90), height() - 6);
}

void TsbSearchFilterStrip::notifyChanged() {
	static const char *kTypes[] = { "All", "Media", "Text", "Other" };
	static const char *kScopes[] = { "Current Chat", "All Chats" };
	::TeleStream::SearchFilterState st;
	st.case_sensitive = _caseSensitive;
	st.type_filter = kTypes[_typeIndex];
	st.scope_filter = kScopes[_scopeIndex];
	::TeleStream::TeleStreamRuntime::instance().setSearchFilterState(st);
	update();
	if (_onChanged) _onChanged();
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
		if (rectCaseBtn().contains(pt)) {
			_caseSensitive = !_caseSensitive;
			notifyChanged();
			e->accept();
			return;
		}
		if (rectTypeBtn().contains(pt)) {
			auto *menu = new Ui::PopupMenu(this, st::popupMenuWithIcons);
			menu->setDeleteOnHide(true);
			static const char *kTypeLabels[] = { "All", "Media", "Text", "Other" };
			for (int i = 0; i < 4; ++i) {
				const QString lbl = (_typeIndex == i)
					? QString("✓ %1").arg(QLatin1String(kTypeLabels[i]))
					: QString("   %1").arg(QLatin1String(kTypeLabels[i]));
				menu->addAction(lbl, [=] {
					_typeIndex = i;
					notifyChanged();
				});
			}
			menu->popup(mapToGlobal(rectTypeBtn().bottomLeft() + QPoint(0, 4)));
			e->accept();
			return;
		}
		if (rectScopeBtn().contains(pt)) {
			auto *menu = new Ui::PopupMenu(this, st::popupMenuWithIcons);
			menu->setDeleteOnHide(true);
			static const char *kScopeLabels[] = { "Current Chat", "All Chats" };
			for (int i = 0; i < 2; ++i) {
				const QString lbl = (_scopeIndex == i)
					? QString("✓ %1").arg(QLatin1String(kScopeLabels[i]))
					: QString("   %1").arg(QLatin1String(kScopeLabels[i]));
				menu->addAction(lbl, [=] {
					_scopeIndex = i;
					notifyChanged();
				});
			}
			menu->popup(mapToGlobal(rectScopeBtn().bottomLeft() + QPoint(0, 4)));
			e->accept();
			return;
		}
	}
	Ui::RpWidget::mousePressEvent(e);
}

void TsbSearchFilterStrip::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	QFont f = font();
	f.setPixelSize(11);
	f.setBold(true);
	p.setFont(f);

	const QColor searchBg = st::filterInputInactiveBg->c;
	const QColor hoverBg = st::windowBgOver->c;
	const QColor activeBg = st::windowBgActive->c;
	const QColor activeFg = st::windowFgActive->c;
	const QColor normalFg = st::windowFg->c;
	const QColor borderCol = st::filterInputBorderFg->c;

	const auto drawChip = [&](const QRect &r, const QString &txt, bool active, bool hovered) {
		QPainterPath path;
		path.addRoundedRect(QRectF(r), r.height() / 2.0, r.height() / 2.0);
		const QColor bg = active ? activeBg : (hovered ? hoverBg : searchBg);
		const QColor bd = active ? activeBg : (hovered ? WithAlpha(activeBg, 140) : borderCol);
		p.fillPath(path, bg);
		p.setPen(QPen(bd, 1.0));
		p.drawPath(path);
		p.setPen(active ? activeFg : normalFg);
		p.drawText(r.adjusted(4, 0, -4, 0), Qt::AlignCenter, txt);
	};

	static const char *kTypes[] = { "All ▾", "Media ▾", "Text ▾", "Other ▾" };
	static const char *kScopes[] = { "Filter ▾", "All ▾" };

	drawChip(rectCaseBtn(), u"Aa"_q, _caseSensitive, _hoverIdx == 0);
	drawChip(rectTypeBtn(), QString::fromUtf8(kTypes[_typeIndex]), _typeIndex != 0, _hoverIdx == 1);
	drawChip(rectScopeBtn(), QString::fromUtf8(kScopes[_scopeIndex]), _scopeIndex != 0, _hoverIdx == 2);
}

// ============================================================================
// TsbSpecialMessagesDock — 100% Telegram-Themed & Functional Special Messages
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
	QObject::connect(&_pollTimer, &QTimer::timeout, this, [=] {
		pollSpecialMessages();
	});
	_pollTimer.start(500);
}

void TsbSpecialMessagesDock::pollSpecialMessages() {
	const auto rev = ::TeleStream::TeleStreamRuntime::instance().specialMessagesRevision();
	if (rev != _lastRevision) {
		_lastRevision = rev;
		refreshEntries();
		if (auto *p = parentWidget()) {
			QResizeEvent re(p->size(), p->size());
			QCoreApplication::sendEvent(p, &re);
		}
	}
}

void TsbSpecialMessagesDock::refreshEntries() {
	_rows.clear();
	const auto entries = ::TeleStream::TeleStreamRuntime::instance().snapshotSpecialMessages();
	for (const auto &e : entries) {
		RowItem r;
		r.title = ToQ(e.title);
		r.tag = ToQ(e.tag);
		r.chatTitle = ToQ(e.chat_title);
		r.messageId = e.message_id;
		try {
			if (!e.chat_id.empty()) r.chatId = std::stoull(e.chat_id);
		} catch (...) {
			r.chatId = 0;
		}
		_rows.push_back(std::move(r));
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

QRect TsbSpecialMessagesDock::rectRowDelBtn(int rowY) const {
	return QRect(width() - 24, rowY + 6, 18, 20);
}

QRect TsbSpecialMessagesDock::rectRowGotoBtn(int rowY) const {
	return QRect(width() - 44, rowY + 6, 18, 20);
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
	int hBtn = 0;
	if (hRow >= 0) {
		const int ry = kHeaderH + hRow * kRowH - _scrollOffset;
		if (rectRowDelBtn(ry).contains(pt)) hBtn = 2;
		else if (_rows[hRow].chatId != 0 && _rows[hRow].messageId > 0 && rectRowGotoBtn(ry).contains(pt)) hBtn = 1;
	}
	if (hAdd != _hoverAdd || hCol != _hoverCollapse || hRow != _hoverRow || hBtn != _hoverRowBtn) {
		_hoverAdd = hAdd;
		_hoverCollapse = hCol;
		_hoverRow = hRow;
		_hoverRowBtn = hBtn;
		update();
	}
	Ui::RpWidget::mouseMoveEvent(e);
}

void TsbSpecialMessagesDock::leaveEventHook(QEvent *e) {
	_hoverAdd = false;
	_hoverCollapse = false;
	_hoverRow = -1;
	_hoverRowBtn = 0;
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
			// Native Telegram-themed Add Special Message modal box
			_controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(rpl::single(u"Pin Special Message"_q));
				box->setWidth(st::boxWidth);

				const QString inputCss = QString(
					"QLineEdit { background-color: %1; color: %2; border: 1px solid %3; "
					"border-radius: 6px; padding: 6px 10px; font-size: 13px; }"
					"QLineEdit:focus { border: 1px solid %4; }"
				).arg(st::filterInputInactiveBg->c.name(),
					  st::windowFg->c.name(),
					  st::shadowFg->c.name(),
					  st::windowBgActive->c.name());

				box->addRow(object_ptr<Ui::FlatLabel>(
					box, rpl::single(u"Title / Label (e.g. Fall 2026 Anime List):"_q), st::boxLabel));
				auto *titleEdit = new QLineEdit(box);
				titleEdit->setStyleSheet(inputCss);
				titleEdit->setPlaceholderText(u"Enter title..."_q);
				box->addRow(object_ptr<QWidget>::fromRaw(titleEdit));

				Ui::AddSkip(box->verticalLayout());
				box->addRow(object_ptr<Ui::FlatLabel>(
					box, rpl::single(u"Tag / Search Token (e.g. #F2026AL_01):"_q), st::boxLabel));
				auto *tagEdit = new QLineEdit(box);
				tagEdit->setStyleSheet(inputCss);
				tagEdit->setText(u"#"_q);
				box->addRow(object_ptr<QWidget>::fromRaw(tagEdit));

				box->addButton(rpl::single(u"Pin"_q), [=] {
					const auto title = titleEdit->text().trimmed();
					const auto tag = tagEdit->text().trimmed();
					if (title.isEmpty() && tag.isEmpty()) {
						_controller->showToast(u"Please enter a title or #TAG"_q);
						return;
					}
					::TeleStream::TeleStreamRuntime::instance().addSpecialMessage(
						(title.isEmpty() ? tag : title).toUtf8().toStdString(),
						tag.toUtf8().toStdString());
					_controller->showToast(u"Pinned Special Message: "_q + (tag.isEmpty() ? title : tag));
					box->closeBox();
				});
				box->addButton(rpl::single(u"Cancel"_q), [=] {
					box->closeBox();
				});
			}));
			e->accept();
			return;
		}
		const int idx = rowAtY(pt.y());
		if (idx >= 0 && idx < int(_rows.size())) {
			const int ry = kHeaderH + idx * kRowH - _scrollOffset;
			if (rectRowDelBtn(ry).contains(pt)) {
				const auto removedTag = _rows[idx].tag.isEmpty() ? _rows[idx].title : _rows[idx].tag;
				::TeleStream::TeleStreamRuntime::instance().removeSpecialMessage(size_t(idx));
				_controller->showToast(u"Removed Special Message: "_q + removedTag);
				e->accept();
				return;
			}
			if (_rows[idx].chatId != 0 && _rows[idx].messageId > 0 && rectRowGotoBtn(ry).contains(pt)) {
				_controller->showPeerHistory(
					PeerId(_rows[idx].chatId),
					Window::SectionShow::Way::Forward,
					MsgId(_rows[idx].messageId));
				e->accept();
				return;
			}
			// Default row click: if we have chatId+msgId and no tag, jump to message; else search tag!
			if (_rows[idx].tag.isEmpty() && _rows[idx].chatId != 0 && _rows[idx].messageId > 0) {
				_controller->showPeerHistory(
					PeerId(_rows[idx].chatId),
					Window::SectionShow::Way::Forward,
					MsgId(_rows[idx].messageId));
			} else {
				const auto tag = _rows[idx].tag.isEmpty() ? _rows[idx].title : _rows[idx].tag;
				if (_rows[idx].chatId != 0) {
					_controller->showPeerHistory(PeerId(_rows[idx].chatId), Window::SectionShow::Way::Forward);
				}
				::TeleStream::TeleStreamRuntime::instance().hub().log_module(
					"INFO", "UI", "Special Message clicked: " + tag.toUtf8().toStdString());
				if (_onJumpToTag) {
					_onJumpToTag(tag);
				}
			}
			e->accept();
			return;
		}
	} else if (e->button() == Qt::RightButton) {
		const int idx = rowAtY(pt.y());
		if (idx >= 0 && idx < int(_rows.size())) {
			const auto removedTag = _rows[idx].tag.isEmpty() ? _rows[idx].title : _rows[idx].tag;
			::TeleStream::TeleStreamRuntime::instance().removeSpecialMessage(size_t(idx));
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

	const QColor bgMain = st::dialogsBg->c;
	const QColor bgHead = st::filterInputInactiveBg->c;
	const QColor bgHover = st::windowBgOver->c;
	const QColor fgMain = st::windowFg->c;
	const QColor fgSub = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;
	const QColor accentTxt = st::windowActiveTextFg->c;
	const QColor errCol = st::attentionButtonFg->c;

	// Background + top divider strictly from theme
	p.fillRect(rect(), bgMain);
	p.fillRect(0, 0, width(), 1, st::shadowFg->c);

	// Header bar: 📌 SPECIAL MESSAGES (count)  [+] [▾]
	p.fillRect(0, 1, width(), kHeaderH - 1, bgHead);
	QFont fHead = font();
	fHead.setPixelSize(11);
	fHead.setBold(true);
	p.setFont(fHead);
	p.setPen(accentTxt);
	p.drawText(QRect(10, 1, width() - 90, kHeaderH), Qt::AlignLeft | Qt::AlignVCenter,
		QString("📌 SPECIAL MESSAGES (%1)").arg(_rows.size()));

	const auto drawHeadBtn = [&](const QRect &r, const QString &txt, bool hov) {
		if (hov) {
			QPainterPath bp;
			bp.addRoundedRect(QRectF(r), 4.0, 4.0);
			p.fillPath(bp, WithAlpha(accent, 55));
		}
		p.setPen(hov ? accentTxt : fgMain);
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
		p.setPen(fgSub);
		p.drawText(QRect(10, kHeaderH + 4, width() - 20, 24),
			Qt::AlignLeft | Qt::AlignVCenter,
			u"Right-click any message → Pin to Sidebar, or click +"_q);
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
			p.fillPath(rp, bgHover);
		}

		// Row index
		p.setFont(fNum);
		p.setPen(fgSub);
		p.drawText(QRect(10, y, 20, kRowH), Qt::AlignLeft | Qt::AlignVCenter, QString::number(i + 1));

		int rightX = width() - 8;
		if (i == _hoverRow) {
			// Hover Del & Goto buttons
			const QRect delR = rectRowDelBtn(y);
			if (_hoverRowBtn == 2) {
				QPainterPath dp; dp.addRoundedRect(QRectF(delR), 4.0, 4.0);
				p.fillPath(dp, WithAlpha(errCol, 65));
			}
			p.setFont(fTag);
			p.setPen(errCol);
			p.drawText(delR, Qt::AlignCenter, u"✕"_q);
			rightX = delR.left() - 2;

			if (_rows[i].chatId != 0 && _rows[i].messageId > 0) {
				const QRect goR = rectRowGotoBtn(y);
				if (_hoverRowBtn == 1) {
					QPainterPath gp; gp.addRoundedRect(QRectF(goR), 4.0, 4.0);
					p.fillPath(gp, WithAlpha(accent, 65));
				}
				p.setPen(accentTxt);
				p.drawText(goR, Qt::AlignCenter, u"↗"_q);
				rightX = goR.left() - 2;
			}
		}

		// Right-aligned #TAG pill using theme accent
		const QString &tag = _rows[i].tag;
		int tagW = 0;
		if (!tag.isEmpty()) {
			QFontMetrics fmTag(fTag);
			tagW = std::min(104, fmTag.horizontalAdvance(tag) + 12);
			const QRect tagR(rightX - tagW, y + 6, tagW, kRowH - 12);
			QPainterPath tp;
			tp.addRoundedRect(QRectF(tagR), 4.0, 4.0);
			p.fillPath(tp, WithAlpha(accent, 40));
			p.setFont(fTag);
			p.setPen(accentTxt);
			p.drawText(tagR.adjusted(4, 0, -4, 0), Qt::AlignCenter,
				fmTag.elidedText(tag, Qt::ElideRight, tagW - 8));
			rightX = tagR.left() - 4;
		}

		// Title
		p.setFont(fTitle);
		p.setPen(fgMain);
		const int titleW = std::max(30, rightX - 30);
		QFontMetrics fmTitle(fTitle);
		p.drawText(QRect(30, y, titleW, kRowH), Qt::AlignLeft | Qt::AlignVCenter,
			fmTitle.elidedText(_rows[i].title, Qt::ElideRight, titleW));
	}
}

} // namespace Settings
