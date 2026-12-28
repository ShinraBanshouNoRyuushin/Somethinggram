/*
Somethinggram — 100% Native Qt/ANGLE TSB Main-UI Widgets Implementation.
- 100% Telegram Theme (st::*) coloration across every graphical entity
- Animated, sectioned, interactive TSB Upload Queue Dialog (Active/Queued/Completed/Failed)
- Inline Search Bar Filter Controls (Aa | All ▾ | Filter ▾) with real Ui::PopupMenu dropdowns
- Vertically & Horizontally Scalable Special Messages Dock with Full Wrapped Message Content
  and Per-Chat #TAG Search (zero #MSG_ID tags, zero unwanted search box popups)
- On-Demand Cloud Media Streaming & TSB-style Livestream Playlist Modal (zero download required)
- Post-Crash Transaction Resume Helper
- Somethinggram Version & Latest Releases Pop-Up Box
*/
#include "settings/sections/tsb_ui_widgets.h"
#include "settings/sections/sg_media_player_window.h"
#include "settings/sections/settings_telestream.h"

#include "base/weak_ptr.h"
#include "core/file_utilities.h"
#include "core/version.h"
#include "data/data_document.h"
#include "data/data_poll.h"
#include "data/data_todo_list.h"
#include "data/data_file_origin.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_web_page.h"
#include "apiwrap.h"
#include "dialogs/dialogs_key.h"
#include "history/history.h"
#include "history/history_item.h"
#include "iv/iv_rich_page.h"
#include "main/main_session.h"
#include "media/streaming/media_streaming_loader.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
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

#include <crl/crl_on_main.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QGuiApplication>
#include <QtGui/QLinearGradient>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QResizeEvent>
#include <QtGui/QWheelEvent>
#include <QtWidgets/QFileDialog>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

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

constexpr int kResizerH = 6;
constexpr int kHeaderH = 30;
constexpr int kMinExpandedH = 110;
constexpr int kDefaultAutoMaxH = 360;

// ============================================================================
// On-Demand Cloud Stream Bridge (0% Download Required via Media::Streaming::Loader)
// ============================================================================
struct CloudStreamBridge : std::enable_shared_from_this<CloudStreamBridge> {
	base::weak_ptr<Main::Session> weakSession;
	DocumentId docId = 0;
	Data::FileOrigin origin;
	uint64_t totalSize = 0;

	// Main-thread-only loader state
	std::unique_ptr<Media::Streaming::Loader> loader;
	rpl::lifetime loaderLife;

	// Cross-thread synchronization & pipelined multi-chunk RAM LRU cache
	std::mutex mu;
	std::unordered_map<int64, QByteArray> cache;
	std::deque<int64> cacheOrder;
	std::unordered_map<int64, std::vector<std::shared_ptr<std::promise<QByteArray>>>> inflight;
	std::unordered_set<int64> prefetchedInflight;
	size_t maxCacheParts = 64;

	~CloudStreamBridge() {
		if (loader) {
			auto rawLoader = std::shared_ptr<Media::Streaming::Loader>(loader.release());
			auto life = std::make_shared<rpl::lifetime>(std::move(loaderLife));
			crl::on_main(weakSession, [rawLoader, life] {
				if (rawLoader) rawLoader->stop();
			});
		}
	}

	void schedulePartsOnMain(std::vector<int64> offsets) {
		if (offsets.empty()) return;
		auto self = shared_from_this();
		crl::on_main(weakSession, [self, offsets = std::move(offsets)] {
			const auto session = self->weakSession.get();
			if (!session) {
				for (int64 off : offsets) self->resolveOffset(off, QByteArray());
				return;
			}
			if (!self->loader) {
				const auto doc = session->data().document(self->docId);
				if (!doc) {
					for (int64 off : offsets) self->resolveOffset(off, QByteArray());
					return;
				}
				self->loader = doc->createStreamingLoader(self->origin, false);
				if (!self->loader) {
					for (int64 off : offsets) self->resolveOffset(off, QByteArray());
					return;
				}
				self->loader->parts(
				) | rpl::on_next([self](Media::Streaming::LoadedPart &&part) {
					if (part.offset == Media::Streaming::LoadedPart::kFailedOffset) {
						self->failAllInflight();
					} else {
						self->resolveOffset(part.offset, part.bytes);
					}
				}, self->loaderLife);
			}
			for (int64 off : offsets) {
				self->loader->load(off);
			}
		});
	}

	std::string fetchRange(uint64_t offset, size_t length) {
		if (length == 0) return {};
		constexpr uint64_t kPart = uint64_t(Media::Streaming::Loader::kPartSize);
		const int64 aligned = int64((offset / kPart) * kPart);
		const size_t innerOff = size_t(offset - uint64_t(aligned));

		const auto rs = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		const int prefetchCount = std::clamp(rs.stream_prefetch_chunks, 4, 32);

		QByteArray partData;
		std::future<QByteArray> fut;
		std::vector<int64> toSchedule;

		{
			std::lock_guard<std::mutex> lk(mu);
			maxCacheParts = std::max<size_t>(48, size_t(prefetchCount) * 3);
			auto cit = cache.find(aligned);
			if (cit != cache.end()) {
				partData = cit->second;
			} else {
				auto prom = std::make_shared<std::promise<QByteArray>>();
				fut = prom->get_future();
				auto &waiters = inflight[aligned];
				if (waiters.empty() && prefetchedInflight.find(aligned) == prefetchedInflight.end()) {
					prefetchedInflight.insert(aligned);
					toSchedule.push_back(aligned);
				}
				waiters.push_back(std::move(prom));
			}
			// Parallel lookahead prefetch of next stream_prefetch_chunks parts (eliminates 1-part RTT bottleneck!)
			for (int k = 1; k <= prefetchCount; ++k) {
				const uint64_t nextOff = uint64_t(aligned) + uint64_t(k) * kPart;
				if (totalSize > 0 && nextOff >= totalSize) break;
				const int64 nextAligned = int64(nextOff);
				if (cache.find(nextAligned) == cache.end()
					&& inflight.find(nextAligned) == inflight.end()
					&& prefetchedInflight.find(nextAligned) == prefetchedInflight.end()) {
					prefetchedInflight.insert(nextAligned);
					toSchedule.push_back(nextAligned);
				}
			}
		}

		if (!toSchedule.empty()) {
			schedulePartsOnMain(std::move(toSchedule));
		}

		if (partData.isEmpty() && fut.valid()) {
			if (fut.wait_for(std::chrono::seconds(20)) == std::future_status::ready) {
				partData = fut.get();
			} else {
				return {};
			}
		}

		if (partData.isEmpty() || innerOff >= size_t(partData.size())) {
			return {};
		}
		std::string out;
		const size_t firstAvail = size_t(partData.size()) - innerOff;
		const size_t firstTake = std::min(length, firstAvail);
		out.append(partData.constData() + innerOff, firstTake);

		// Coalesce any contiguous prefetched parts already warm in RAM cache
		if (out.size() < length && firstTake == firstAvail) {
			std::lock_guard<std::mutex> lk(mu);
			uint64_t nextOff = uint64_t(aligned) + kPart;
			while (out.size() < length) {
				auto nit = cache.find(int64(nextOff));
				if (nit == cache.end() || nit->second.isEmpty()) break;
				const size_t need = length - out.size();
				const size_t take = std::min(need, size_t(nit->second.size()));
				out.append(nit->second.constData(), take);
				if (take < size_t(nit->second.size())) break;
				nextOff += kPart;
			}
		}
		return out;
	}

	void resolveOffset(int64 offset, const QByteArray &bytes) {
		std::vector<std::shared_ptr<std::promise<QByteArray>>> waiters;
		{
			std::lock_guard<std::mutex> lk(mu);
			prefetchedInflight.erase(offset);
			if (!bytes.isEmpty()) {
				if (cache.find(offset) == cache.end()) {
					cacheOrder.push_back(offset);
					while (cacheOrder.size() > maxCacheParts) {
						cache.erase(cacheOrder.front());
						cacheOrder.pop_front();
					}
				}
				cache[offset] = bytes;
			}
			auto it = inflight.find(offset);
			if (it != inflight.end()) {
				waiters = std::move(it->second);
				inflight.erase(it);
			}
		}
		for (auto &p : waiters) {
			try { p->set_value(bytes); } catch (...) {}
		}
	}

	void failAllInflight() {
		std::vector<std::shared_ptr<std::promise<QByteArray>>> allWaiters;
		{
			std::lock_guard<std::mutex> lk(mu);
			for (auto &[off, vec] : inflight) {
				for (auto &p : vec) allWaiters.push_back(std::move(p));
			}
			inflight.clear();
			prefetchedInflight.clear();
		}
		for (auto &p : allWaiters) {
			try { p->set_value(QByteArray()); } catch (...) {}
		}
	}
};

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
		_timer.setTimerType(Qt::CoarseTimer);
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

					QPainterPath barP;
					barP.addRoundedRect(QRectF(cardR.left() + 1, cardR.top() + 6, 3.5, cardR.height() - 12), 2.0, 2.0);
					p.fillPath(barP, badgeCol);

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
						drawActBtn(u"✕"_q, errCol, 1); // 1 = Cancel + remove message entity
					} else if (u.status == "failed") {
						drawActBtn(u"✕"_q, fgSub, 2); // 2 = Dismiss
						drawActBtn(u"↻"_q, accentTxt, 3); // 3 = Retry
					} else {
						drawActBtn(u"✕"_q, fgSub, 2); // 2 = Dismiss
					}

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
						_controller->showToast(QString("Cancelled upload #%1 & removed from chat").arg(h.id));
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
// RegisterCloudStreamUrl — Zero-Download On-Demand Cloud Media Streaming
// ============================================================================
QString RegisterCloudStreamUrl(
		not_null<DocumentData*> document,
		FullMsgId originId) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	const QString name = document->filename().isEmpty()
		? QString("telegram_media_%1").arg(document->id)
		: document->filename();

	// Fast-path: if already downloaded locally, stream directly from disk
	const QString localPath = document->filepath(true);
	if (!localPath.isEmpty() && QFileInfo::exists(localPath)) {
		const auto url = rt.registerStreamFile(
			localPath.toUtf8().toStdString(),
			name.toUtf8().toStdString());
		return ToQ(url);
	}

	// Zero-download on-demand MTProto cloud streaming via Media::Streaming::Loader
	auto bridge = std::make_shared<CloudStreamBridge>();
	bridge->weakSession = base::make_weak(&document->session());
	bridge->docId = document->id;
	bridge->origin = Data::FileOrigin(originId);

	const uint64_t totalSize = uint64_t(std::max<int64>(0, document->size));
	bridge->totalSize = totalSize;
	const std::string mime = document->mimeString().isEmpty()
		? std::string()
		: document->mimeString().toUtf8().toStdString();

	const auto url = rt.registerCloudStreamTarget(
		name.toUtf8().toStdString(),
		totalSize,
		mime,
		[bridge](uint64_t offset, size_t length) -> std::string {
			return bridge->fetchRange(offset, length);
		});
	return ToQ(url);
}

// ============================================================================
// ShowLivestreamPlaylistBox — TSB-Style Livestream Playlist Modal
// ============================================================================
void ShowLivestreamPlaylistBox(
		not_null<Window::SessionController*> controller,
		const QString &playlistUrl,
		const QString &localPath,
		int itemCount,
		FullMsgId firstItemId) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	rt.hub().log_module("INFO", "PLAYLIST", "Opened Livestream Playlist modal (" + std::to_string(itemCount) + " items): " + ::TeleStream::TeleStreamRuntime::redactUrlToken(playlistUrl.toUtf8().toStdString()));

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(QString("Livestream Playlist (%1 items)").arg(itemCount)));
		box->setWidth(st::boxWideWidth);

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(u"Direct zero-download 127.0.0.1 Range-streaming M3U8 playlist ready for VLC, mpv, PotPlayer, or in-app playback:"_q),
			st::boxLabel));

		Ui::AddSkip(box->verticalLayout());

		const auto urlLabel = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(playlistUrl),
			st::boxLabel));
		urlLabel->setSelectable(true);

		Ui::AddSkip(box->verticalLayout());
		Ui::AddDivider(box->verticalLayout());
		Ui::AddSkip(box->verticalLayout());

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Open in Somethinggram Player (libmpv)"_q),
			st::settingsButton,
			{ &st::menuIconVideoChat }
		)->setClickedCallback([=] {
			box->closeBox();
			const auto target = (!localPath.isEmpty() && QFileInfo::exists(localPath)) ? localPath : playlistUrl;
			OpenPlaylistInInternalPlayer(target, QString("Livestream Playlist"));
			controller->showToast(u"Opened playlist in Somethinggram Player (libmpv)"_q);
		});

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Copy Playlist URL"_q),
			st::settingsButton,
			{ &st::menuIconLink }
		)->setClickedCallback([=] {
			QGuiApplication::clipboard()->setText(playlistUrl);
			controller->showToast(u"Copied Livestream Playlist URL to clipboard"_q);
		});

		AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(u"Open in External Player (VLC / mpv / Default)"_q),
			st::settingsButton,
			{ &st::menuIconVideoChat }
		)->setClickedCallback([=] {
			if (!localPath.isEmpty() && QFileInfo::exists(localPath)) {
				File::OpenUrl(QUrl::fromLocalFile(localPath).toString());
			} else {
				File::OpenUrl(playlistUrl);
			}
			controller->showToast(u"Launched Livestream Playlist in external player"_q);
		});

		if (firstItemId.msg > 0) {
			AddButtonWithIcon(
				box->verticalLayout(),
				rpl::single(u"Play First Item In-App"_q),
				st::settingsButton,
				{ &st::menuIconVideoChat }
			)->setClickedCallback([=] {
				if (const auto m = controller->session().data().message(firstItemId)) {
					if (const auto media = m->media()) {
						if (const auto doc = media->document()) {
							box->closeBox();
							controller->openDocument(doc, true, { firstItemId });
							return;
						}
					}
				}
				controller->showToast(u"Could not locate media item for in-app playback"_q);
			});
		}

		box->addButton(rpl::single(u"Close"_q), [=] {
			box->closeBox();
		});
	}));
}

// ============================================================================
// ResumePendingSomethinggramTransactions — Post-Crash Auto-Resume
// ============================================================================
void ResumePendingSomethinggramTransactions(not_null<Main::Session*> session) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	const auto pending = rt.loadPendingTransactions();
	if (pending.empty()) {
		return;
	}
	int resumedDl = 0;
	int restoredUp = 0;
	for (const auto &tx : pending) {
		if (tx.kind == "download" && tx.peer_id != 0 && tx.message_id > 0) {
			const FullMsgId fid(PeerId(tx.peer_id), MsgId(tx.message_id));
			if (const auto item = session->data().message(fid)) {
				if (const auto media = item->media()) {
					if (const auto doc = media->document()) {
						if (doc->filepath(true).isEmpty()) {
							doc->save(Data::FileOrigin(fid), tx.file_path.empty() ? QString() : ToQ(tx.file_path));
							++resumedDl;
						}
					}
				}
			}
		} else if (tx.kind == "upload" && !tx.file_path.empty() && QFileInfo::exists(ToQ(tx.file_path))) {
			rt.enqueueUploadFile(tx.file_path);
			++restoredUp;
		}
	}
	if (resumedDl > 0 || restoredUp > 0) {
		rt.hub().log_module("INFO", "RECOVERY",
			"Crash-resilient transaction ledger recovered " + std::to_string(resumedDl)
			+ " download(s) and " + std::to_string(restoredUp) + " upload(s).");
	}
}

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
			controller->showToast(u"Cleared Upload Queue & removed uploading messages"_q);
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
			"• Crash-Resistant Async Logger & Persistent Transaction Resume Ledger\n"
			"• Scalable Special Messages Dock with Full Content & Per-Chat #TAG Search\n"
			"• Zero-Download On-Demand Cloud Streaming & Livestream M3U8 Playlists\n"
			"• Inline Search Bar Filter Controls (Aa, Type, Scope)\n"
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
	_pollTimer.setTimerType(Qt::CoarseTimer);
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
// ============================================================================
TsbSearchFilterStrip::TsbSearchFilterStrip(QWidget *parent)
: Ui::RpWidget(parent) {
	setFixedSize(preferredWidth(), 32);
	setFocusPolicy(Qt::NoFocus);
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
			menu->deleteOnHide(true);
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
			menu->deleteOnHide(true);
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
// TsbSpecialMessagesDock — Vertically & Horizontally Scalable Special Messages
// - Top 6px drag-resizer handle (matching TSB #tsb-resizer-h) + double-click reset
// - Horizontal reflow automatically matches left sidebar divider width
// - Full wrapped message text content per card (zero #MSG_ID fabrication)
// - Clicking any #tag inside pinned content searches EXCLUSIVELY inside that chat
// ============================================================================
TsbSpecialMessagesDock::TsbSpecialMessagesDock(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Ui::RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	_customHeight = ::TeleStream::TeleStreamRuntime::instance().specialPaneHeight();
	refreshEntries();
	QObject::connect(&_pollTimer, &QTimer::timeout, this, [=] {
		pollSpecialMessages();
	});
	_pollTimer.setTimerType(Qt::CoarseTimer);
	_pollTimer.start(500);
	const auto weakBoot = base::make_weak(this);
	QTimer::singleShot(2500, this, [weakBoot] {
		if (const auto dock = weakBoot.get()) {
			dock->refreshEntries();
		}
	});
	QTimer::singleShot(6000, this, [weakBoot] {
		if (const auto dock = weakBoot.get()) {
			dock->refreshEntries();
		}
	});
}

void TsbSpecialMessagesDock::pollSpecialMessages() {
	const auto rev = ::TeleStream::TeleStreamRuntime::instance().specialMessagesRevision();
	if (rev != _lastRevision) {
		_lastRevision = rev;
		refreshEntries();
		notifyParentRelayout();
	}
}

static QString SanitizeTableCell(const QString &raw) {
	QString s = raw;
	s.replace(QChar('\r'), QChar(' '));
	s.replace(QChar('\n'), QChar(' '));
	s.replace(QChar('|'), QChar(0x00A6)); // broken bar so '|' strictly delimits columns
	return s.simplified();
}

static void AppendRichPageBlocks(
		const std::vector<Iv::RichPage::Block> &blocks,
		QStringList &outLines) {
	using Kind = Iv::RichPage::BlockKind;
	for (const auto &b : blocks) {
		switch (b.kind) {
		case Kind::Table: {
			const QString tblTitle = b.text.text.text.trimmed();
			if (!tblTitle.isEmpty()) {
				outLines.push_back(tblTitle);
			}
			bool emittedHeaderSep = false;
			for (size_t ri = 0; ri < b.tableRows.size(); ++ri) {
				const auto &tr = b.tableRows[ri];
				QStringList cellTexts;
				bool rowIsHeader = false;
				for (const auto &cell : tr.cells) {
					cellTexts.push_back(SanitizeTableCell(cell.text.text.text));
					if (cell.header) rowIsHeader = true;
				}
				if (cellTexts.isEmpty()) continue;
				outLines.push_back(u"| "_q + cellTexts.join(u" | "_q) + u" |"_q);
				if (!emittedHeaderSep && (rowIsHeader || ri == 0) && b.tableRows.size() > 1) {
					QStringList seps;
					for (int ci = 0; ci < cellTexts.size(); ++ci) seps.push_back(u"---"_q);
					outLines.push_back(u"| "_q + seps.join(u" | "_q) + u" |"_q);
					emittedHeaderSep = true;
				}
			}
			if (!b.caption.text.text.trimmed().isEmpty()) {
				outLines.push_back(b.caption.text.text.trimmed());
			}
			break;
		}
		case Kind::List: {
			int ord = 1;
			for (const auto &li : b.listItems) {
				QString prefix;
				if (li.taskState == Iv::RichPage::TaskState::Checked) prefix = u"[x] "_q;
				else if (li.taskState == Iv::RichPage::TaskState::Unchecked) prefix = u"[ ] "_q;
				else if (b.listKind == Iv::RichPage::ListKind::Ordered) prefix = QString::number(ord++) + u". "_q;
				else prefix = u"• "_q;
				const QString txt = li.text.text.text.trimmed();
				if (!txt.isEmpty()) outLines.push_back(prefix + txt);
				if (!li.blocks.empty()) AppendRichPageBlocks(li.blocks, outLines);
			}
			break;
		}
		default: {
			const QString txt = b.text.text.text.trimmed();
			if (!txt.isEmpty()) outLines.push_back(txt);
			if (!b.blocks.empty()) AppendRichPageBlocks(b.blocks, outLines);
			const QString cap = b.caption.text.text.trimmed();
			if (!cap.isEmpty() && cap != txt) outLines.push_back(cap);
			break;
		}
		}
	}
}

struct DockParsedTableRow {
	QStringList cells;
	bool isHeader = false;
};

struct DockContentBlock {
	bool isTable = false;
	QString text; // non-table paragraph
	std::vector<DockParsedTableRow> rows;
	int colCount = 0;
};

static bool IsPipeTableLine(const QString &line) {
	const QString t = line.trimmed();
	return t.size() >= 3 && t.startsWith(QChar('|')) && t.endsWith(QChar('|'));
}

static bool IsTableSeparatorRow(const QStringList &cells) {
	if (cells.isEmpty()) return false;
	for (const auto &c : cells) {
		const QString t = c.trimmed();
		if (t.isEmpty()) return false;
		for (QChar ch : t) {
			if (ch != QChar('-') && ch != QChar(':')) return false;
		}
	}
	return true;
}

static QStringList SplitPipeTableCells(const QString &line) {
	QString t = line.trimmed();
	if (t.startsWith(QChar('|'))) t = t.mid(1);
	if (t.endsWith(QChar('|'))) t.chop(1);
	QStringList parts = t.split(QChar('|'));
	for (auto &p : parts) {
		p = p.trimmed();
	}
	return parts;
}

static std::vector<DockContentBlock> ParseSpecialCardBlocks(const QString &fullText) {
	std::vector<DockContentBlock> blocks;
	const QStringList lines = fullText.split(QChar('\n'));
	int i = 0;
	while (i < lines.size()) {
		if (IsPipeTableLine(lines[i])) {
			DockContentBlock tbl;
			tbl.isTable = true;
			int dataIdx = 0;
			while (i < lines.size() && IsPipeTableLine(lines[i])) {
				const QStringList cells = SplitPipeTableCells(lines[i]);
				if (IsTableSeparatorRow(cells)) {
					if (!tbl.rows.empty()) tbl.rows.front().isHeader = true;
					++i;
					continue;
				}
				DockParsedTableRow r;
				r.cells = cells;
				r.isHeader = (dataIdx == 0);
				tbl.colCount = std::max(tbl.colCount, int(cells.size()));
				tbl.rows.push_back(std::move(r));
				++dataIdx;
				++i;
			}
			if (!tbl.rows.empty() && tbl.colCount > 0) {
				for (auto &r : tbl.rows) {
					while (r.cells.size() < tbl.colCount) r.cells.push_back(QString());
				}
				blocks.push_back(std::move(tbl));
			}
		} else {
			DockContentBlock para;
			para.isTable = false;
			para.text = lines[i];
			blocks.push_back(std::move(para));
			++i;
		}
	}
	return blocks;
}

static std::vector<int> ComputeTableColumnWidths(
		const DockContentBlock &tbl,
		int totalW,
		const QFontMetrics &fmBody,
		const QFontMetrics &fmHdr) {
	const int cols = std::max(1, tbl.colCount);
	std::vector<int> maxNatural(cols, 28);
	for (const auto &r : tbl.rows) {
		const QFontMetrics &fm = r.isHeader ? fmHdr : fmBody;
		for (int c = 0; c < cols; ++c) {
			const QString &txt = r.cells[c];
			// Measure longest word or full short label
			const int fullW = fm.horizontalAdvance(txt) + 10;
			int minW = 28;
			for (const QString &w : txt.split(QChar(' '), Qt::SkipEmptyParts)) {
				minW = std::max(minW, fm.horizontalAdvance(w) + 8);
			}
			const int cap = (cols >= 3) ? std::max(minW, std::min(fullW, int(totalW * 0.52))) : fullW;
			maxNatural[c] = std::max(maxNatural[c], cap);
		}
	}
	int sum = 0;
	for (int w : maxNatural) sum += w;
	std::vector<int> widths(cols, totalW / cols);
	if (sum <= 0) return widths;
	int used = 0;
	for (int c = 0; c < cols; ++c) {
		if (c == cols - 1) {
			widths[c] = std::max(28, totalW - used);
		} else {
			const int w = std::clamp(int((double(maxNatural[c]) / double(sum)) * totalW), 28, std::max(28, totalW - (cols - 1 - c) * 28));
			widths[c] = w;
			used += w;
		}
	}
	return widths;
}

QString ExtractSpecialMessageText(not_null<HistoryItem*> item) {
	QString out = item->originalText().text.trimmed();
	// Primary fix (#111): Extract full Iv::RichPage content including BlockKind::Table rows & cells!
	const auto rich = item->fullRichPage() ? item->fullRichPage() : item->richPage();
	if (rich && !rich->blocks.empty()) {
		QStringList richLines;
		AppendRichPageBlocks(rich->blocks, richLines);
		const QString richJoined = richLines.join(u"\n"_q).trimmed();
		if (!richJoined.isEmpty()) {
			if (out.isEmpty()) {
				out = richJoined;
			} else if (!out.contains(richJoined)) {
				out += u"\n"_q + richJoined;
			}
		}
	}
	if (const auto media = item->media()) {
		if (const auto tl = media->todolist()) {
			QStringList parts;
			if (!tl->title.text.trimmed().isEmpty() && !out.contains(tl->title.text.trimmed())) {
				parts.push_back(tl->title.text.trimmed());
			}
			for (const auto &ti : tl->items) {
				const auto line = ti.text.text.trimmed();
				if (!line.isEmpty()) {
					parts.push_back((ti.completedBy ? u"[x] "_q : u"[ ] "_q) + line);
				}
			}
			if (!parts.isEmpty()) {
				if (!out.isEmpty()) out += u"\n"_q;
				out += parts.join(u"\n"_q);
			}
		}
		if (const auto poll = media->poll()) {
			QStringList parts;
			if (!poll->question.text.trimmed().isEmpty() && !out.contains(poll->question.text.trimmed())) {
				parts.push_back(poll->question.text.trimmed());
			}
			for (const auto &ans : poll->answers) {
				const auto line = ans.text.text.trimmed();
				if (!line.isEmpty()) parts.push_back(u"• "_q + line);
			}
			if (!parts.isEmpty()) {
				if (!out.isEmpty()) out += u"\n"_q;
				out += parts.join(u"\n"_q);
			}
		}
		if (const auto wp = media->webpage()) {
			QStringList wpParts;
			if (!wp->title.isEmpty() && !out.contains(wp->title)) wpParts.push_back(wp->title);
			if (!wp->description.text.isEmpty() && !out.contains(wp->description.text)) wpParts.push_back(wp->description.text);
			if (!wp->displayUrl.isEmpty() && !out.contains(wp->displayUrl)) wpParts.push_back(wp->displayUrl);
			if (!wpParts.isEmpty()) {
				if (!out.isEmpty()) out += u"\n"_q;
				out += wpParts.join(u"\n"_q);
			}
		}
		if (const auto doc = media->document()) {
			if (!doc->filename().isEmpty() && !out.contains(doc->filename())) {
				if (!out.isEmpty()) out += u"\n"_q;
				out += doc->filename();
			}
		}
	}
	const QString notif = item->notificationText().text.trimmed();
	if (out.isEmpty() || (!out.contains(QChar('\n')) && notif.size() > out.size() + 6)) {
		if (!notif.isEmpty()) {
			out = out.isEmpty() ? notif : (out + u"\n"_q + notif);
		}
	}
	return out.trimmed();
}

void TsbSpecialMessagesDock::refreshEntries() {
	_rows.clear();
	const auto entries = ::TeleStream::TeleStreamRuntime::instance().snapshotSpecialMessages();
	auto &session = _controller->session();
	for (size_t idx = 0; idx < entries.size(); ++idx) {
		const auto &e = entries[idx];
		RowItem r;
		r.title = ToQ(e.title);
		r.fullText = ToQ(e.text);
		r.chatTitle = ToQ(e.chat_title);
		r.messageId = e.message_id;
		try {
			if (!e.chat_id.empty()) {
				if (e.chat_id[0] == '-') {
					const int64_t signedId = std::stoll(e.chat_id);
					if (signedId <= -1000000000000LL) {
						r.chatId = peerFromChannel(ChannelId(uint64_t(-(signedId + 1000000000000LL)))).value;
					} else {
						r.chatId = peerFromChat(ChatId(uint64_t(-signedId))).value;
					}
				} else {
					r.chatId = std::stoull(e.chat_id);
				}
			}
		} catch (...) {
			r.chatId = 0;
		}
		if (r.chatId != 0 && r.messageId > 0) {
			const FullMsgId fid(PeerId(r.chatId), MsgId(r.messageId));
			if (const auto liveMsg = session.data().message(fid)) {
				const QString extracted = ExtractSpecialMessageText(liveMsg);
				const bool betterText = !extracted.isEmpty() && (
					extracted.size() > r.fullText.size()
					|| (!r.fullText.contains(QChar('\n')) && extracted.contains(QChar('\n'))));
				if (betterText) {
					r.fullText = extracted;
					const QString liveChat = liveMsg->history()->peer->name();
					if (r.chatTitle.isEmpty()) r.chatTitle = liveChat;
					::TeleStream::TeleStreamRuntime::instance().hub().log_module(
						"INFO", "SPECIAL",
						"Hydrated special pin #" + std::to_string(idx)
						+ " in-memory: chars=" + std::to_string(extracted.size())
						+ " lines=" + std::to_string(extracted.count(QChar('\n')) + 1));
					::TeleStream::TeleStreamRuntime::instance().updateSpecialMessageText(
						idx, extracted.toUtf8().toStdString(), liveChat.toUtf8().toStdString());
				}
			} else {
				const bool wantsRemoteHydrate = r.fullText.isEmpty()
					|| r.fullText == r.title
					|| !r.fullText.contains(QChar('\n'));
				const uint64_t reqKey = (r.chatId << 24) ^ uint64_t(r.messageId);
				if (wantsRemoteHydrate) {
					if (const auto peer = session.data().peerLoaded(PeerId(r.chatId))) {
						if (_hydrateRequested.insert(reqKey).second) {
							::TeleStream::TeleStreamRuntime::instance().hub().log_module(
								"INFO", "SPECIAL",
								"Requesting remote hydration for special pin #" + std::to_string(idx)
								+ " peer=" + std::to_string(r.chatId)
								+ " msgId=" + std::to_string(r.messageId));
							const auto weakDock = base::make_weak(this);
							session.api().requestMessageData(peer, MsgId(r.messageId), [weakDock, idx, fid] {
								if (const auto dock = weakDock.get()) {
									if (const auto loaded = dock->_controller->session().data().message(fid)) {
										const QString extracted = ExtractSpecialMessageText(loaded);
										if (!extracted.isEmpty()) {
											::TeleStream::TeleStreamRuntime::instance().hub().log_module(
												"INFO", "SPECIAL",
												"Remote hydration completed for pin #" + std::to_string(idx)
												+ ": chars=" + std::to_string(extracted.size())
												+ " lines=" + std::to_string(extracted.count(QChar('\n')) + 1));
											::TeleStream::TeleStreamRuntime::instance().updateSpecialMessageText(
												idx, extracted.toUtf8().toStdString(),
												loaded->history()->peer->name().toUtf8().toStdString());
										}
									}
								}
							});
						}
					}
				}
			}
		}
		if (r.fullText.isEmpty()) r.fullText = r.title;
		_rows.push_back(std::move(r));
	}
	computeContentHeight();
	updateDockHeight();
	notifyParentRelayout();
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "SPECIAL",
		"Refreshed Special Messages dock: rows=" + std::to_string(_rows.size())
		+ " contentH=" + std::to_string(_contentHeight)
		+ " dockH=" + std::to_string(height())
		+ " customH=" + std::to_string(_customHeight));
	update();
}

void TsbSpecialMessagesDock::computeContentHeight() {
	if (_rows.empty()) {
		_contentHeight = 0;
		return;
	}
	QFont fBody = font();
	fBody.setPointSizeF(std::max(8.5, fBody.pointSizeF() > 0 ? fBody.pointSizeF() - 0.5 : 9.0));
	QFont fTag = fBody;
	fTag.setBold(true);
	const QFontMetrics fmBody(fBody);
	const QFontMetrics fmTag(fTag);
	const int lineH = std::max(16, fmBody.height() + 2);
	const int effW = (width() > 80) ? width() : 260;
	const int cardW = std::max(120, effW - 18);
	const int maxTextW = std::max(60, cardW - 20);
	static const QRegularExpression kHashtagRe(u"(#[\\p{L}\\p{N}_]+)"_q);

	auto countWrappedLines = [&](const QString &text, int maxW, bool isHdr) {
		const QFontMetrics &fm = isHdr ? fmTag : fmBody;
		int l = 0, cx = 0;
		const QStringList words = text.split(QChar(' '), Qt::SkipEmptyParts);
		if (words.isEmpty()) return 1;
		for (int wi = 0; wi < words.size(); ++wi) {
			const QString &w = words[wi];
			const int ww = fm.horizontalAdvance(w) + (w.contains(QChar('#')) ? 4 : 0);
			const int sp = (cx > 0) ? fm.horizontalAdvance(QChar(' ')) : 0;
			if (cx > 0 && cx + sp + ww > maxW) { ++l; cx = ww; }
			else { cx += sp + ww; }
		}
		return std::max(1, l + 1);
	};

	int totalY = 6;
	for (const auto &row : _rows) {
		const auto blocks = ParseSpecialCardBlocks(row.fullText);
		int bodyH = 0;
		for (const auto &blk : blocks) {
			if (blk.isTable) {
				const auto colW = ComputeTableColumnWidths(blk, maxTextW, fmBody, fmTag);
				for (const auto &tr : blk.rows) {
					int maxCellLines = 1;
					for (int ci = 0; ci < blk.colCount; ++ci) {
						const int cw = std::max(18, colW[ci] - 8);
						maxCellLines = std::max(maxCellLines, countWrappedLines(tr.cells[ci], cw, tr.isHeader));
					}
					bodyH += maxCellLines * lineH + 6;
				}
				bodyH += 4;
			} else {
				if (blk.text.trimmed().isEmpty()) {
					bodyH += lineH / 2;
				} else {
					bodyH += countWrappedLines(blk.text, maxTextW, false) * lineH;
				}
			}
		}
		const int cardH = 22 + std::max(lineH, bodyH) + 10;
		totalY += cardH + 6;
	}
	_contentHeight = totalY + 6;
}

int TsbSpecialMessagesDock::preferredHeight() const {
	if (_collapsed) {
		return kResizerH + kHeaderH;
	}
	const int maxAllowed = parentWidget()
		? std::max(kMinExpandedH, parentWidget()->height() - 120)
		: 600;
	if (_customHeight > 0) {
		return std::clamp(_customHeight, kMinExpandedH, maxAllowed);
	}
	if (_rows.empty()) {
		return kResizerH + kHeaderH + 40;
	}
	const int estimated = (_contentHeight > 0)
		? (kResizerH + kHeaderH + _contentHeight + 8)
		: (kResizerH + kHeaderH + int(_rows.size()) * 74 + 10);
	return std::clamp(estimated, kMinExpandedH, std::min(kDefaultAutoMaxH, maxAllowed));
}

void TsbSpecialMessagesDock::updateDockHeight() {
	const int h = preferredHeight();
	if (height() != h) {
		resize(width(), h);
	}
}

void TsbSpecialMessagesDock::notifyParentRelayout() {
	if (auto *p = parentWidget()) {
		// Asynchronous postEvent prevents synchronous re-entrant recursion into
		// Dialogs::Widget::updateControlsGeometry() while _tsbSpecialMessagesDock.create()
		// is still constructing (fixes 0xC00000FD STATUS_STACK_OVERFLOW on startup).
		QCoreApplication::postEvent(p, new QResizeEvent(p->size(), p->size()));
	}
}

QRect TsbSpecialMessagesDock::rectResizer() const {
	return QRect(0, 0, width(), kResizerH);
}

QRect TsbSpecialMessagesDock::rectCollapseBtn() const {
	return QRect(width() - 28, kResizerH + 3, 24, 24);
}

QRect TsbSpecialMessagesDock::rectAddBtn() const {
	return QRect(width() - 54, kResizerH + 3, 24, 24);
}

void TsbSpecialMessagesDock::triggerPerChatTagSearch(uint64 chatId, const QString &tag) {
	if (tag.isEmpty()) return;
	auto &session = _controller->session();
	History *history = nullptr;
	if (chatId != 0) {
		history = session.data().history(PeerId(chatId));
	} else {
		history = _controller->activeChatCurrent().history();
	}
	if (!history) {
		_controller->showToast(u"Open a chat first to search "_q + tag);
		return;
	}
	::TeleStream::TeleStreamRuntime::instance().hub().log_module(
		"INFO", "UI", "Special Message #TAG clicked (per-chat search): " + tag.toUtf8().toStdString()
		+ " in chat=" + std::to_string(history->peer->id.value));
	_controller->showPeerHistory(history, Window::SectionShow::Way::Forward);
	_controller->searchMessages(tag, Dialogs::Key(history));
}

void TsbSpecialMessagesDock::resizeEvent(QResizeEvent *e) {
	Ui::RpWidget::resizeEvent(e);
	computeContentHeight();
	if (!_resizing && _customHeight == 0) {
		const int targetH = preferredHeight();
		if (height() != targetH) {
			const auto weakSelf = base::make_weak(this);
			QTimer::singleShot(0, this, [weakSelf] {
				if (const auto dock = weakSelf.get()) {
					dock->updateDockHeight();
					dock->notifyParentRelayout();
				}
			});
		}
	}
	update();
}

void TsbSpecialMessagesDock::mouseMoveEvent(QMouseEvent *e) {
	const auto pt = e->pos();
	_hoverPos = pt;

	if (_resizing) {
		const int dy = _resizeStartGlobalY - int(e->globalPosition().y());
		const int maxAllowed = parentWidget()
			? std::max(kMinExpandedH, parentWidget()->height() - 120)
			: 600;
		const int nextH = std::clamp(_resizeStartH + dy, kMinExpandedH, maxAllowed);
		if (nextH != _customHeight) {
			_collapsed = false;
			_customHeight = nextH;
			resize(width(), _customHeight);
			notifyParentRelayout();
			update();
		}
		e->accept();
		return;
	}

	const bool overResizer = rectResizer().contains(pt);
	const bool hAdd = rectAddBtn().contains(pt);
	const bool hCol = rectCollapseBtn().contains(pt);
	bool overInteractive = hAdd || hCol;
	if (!overInteractive) {
		for (const auto &t : _tagHits) {
			if (t.rect.contains(pt)) { overInteractive = true; break; }
		}
	}
	if (!overInteractive) {
		for (const auto &b : _btnHits) {
			if (b.rect.contains(pt)) { overInteractive = true; break; }
		}
	}

	if (overResizer) {
		setCursor(Qt::SizeVerCursor);
	} else if (overInteractive) {
		setCursor(style::cur_pointer);
	} else {
		setCursor(style::cur_default);
	}

	if (overResizer != _hoverResizer || hAdd != _hoverAdd || hCol != _hoverCollapse) {
		_hoverResizer = overResizer;
		_hoverAdd = hAdd;
		_hoverCollapse = hCol;
	}
	update();
	Ui::RpWidget::mouseMoveEvent(e);
}

void TsbSpecialMessagesDock::mouseReleaseEvent(QMouseEvent *e) {
	if (_resizing && e->button() == Qt::LeftButton) {
		_resizing = false;
		::TeleStream::TeleStreamRuntime::instance().setSpecialPaneHeight(_customHeight);
		setCursor(_hoverResizer ? Qt::SizeVerCursor : style::cur_default);
		update();
		e->accept();
		return;
	}
	Ui::RpWidget::mouseReleaseEvent(e);
}

void TsbSpecialMessagesDock::mouseDoubleClickEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton && rectResizer().contains(e->pos())) {
		_customHeight = 0;
		::TeleStream::TeleStreamRuntime::instance().setSpecialPaneHeight(0);
		updateDockHeight();
		notifyParentRelayout();
		update();
		e->accept();
		return;
	}
	Ui::RpWidget::mouseDoubleClickEvent(e);
}

void TsbSpecialMessagesDock::leaveEventHook(QEvent *e) {
	_hoverPos = QPoint(-1, -1);
	_hoverAdd = false;
	_hoverCollapse = false;
	if (!_resizing) {
		_hoverResizer = false;
		setCursor(style::cur_default);
	}
	update();
	Ui::RpWidget::leaveEventHook(e);
}

void TsbSpecialMessagesDock::wheelEvent(QWheelEvent *e) {
	if (!_collapsed && !_rows.empty()) {
		const int viewH = std::max(40, height() - (kResizerH + kHeaderH));
		const int maxScroll = std::max(0, _contentHeight - viewH);
		_scrollOffset = std::clamp(_scrollOffset - (e->angleDelta().y() / 3), 0, maxScroll);
		update();
		e->accept();
		return;
	}
	Ui::RpWidget::wheelEvent(e);
}

void TsbSpecialMessagesDock::mousePressEvent(QMouseEvent *e) {
	const auto pt = e->pos();
	if (e->button() == Qt::LeftButton) {
		// 1. Top vertical drag resizer
		if (rectResizer().contains(pt)) {
			_resizing = true;
			_resizeStartGlobalY = int(e->globalPosition().y());
			_resizeStartH = height();
			setCursor(Qt::SizeVerCursor);
			e->accept();
			return;
		}
		// 2. Collapse / Expand toggle
		if (rectCollapseBtn().contains(pt)) {
			_collapsed = !_collapsed;
			updateDockHeight();
			notifyParentRelayout();
			update();
			e->accept();
			return;
		}
		// 3. Add manual Special Note
		if (rectAddBtn().contains(pt)) {
			_controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(rpl::single(u"Pin Special Message"_q));
				box->setWidth(st::boxWidth);

				box->addRow(object_ptr<Ui::FlatLabel>(
					box, rpl::single(u"Title / Label:"_q), st::boxLabel));
				const auto titleEdit = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					rpl::single(u"e.g. Fall 2026 Anime List"_q)));

				Ui::AddSkip(box->verticalLayout());
				box->addRow(object_ptr<Ui::FlatLabel>(
					box, rpl::single(u"Message Content (include #tags to search inside the active chat):"_q), st::boxLabel));
				const auto contentEdit = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					rpl::single(u"Paste text with #tags..."_q)));

				box->addButton(rpl::single(u"Pin"_q), [=] {
					const auto title = titleEdit->getLastText().trimmed();
					const auto content = contentEdit->getLastText().trimmed();
					if (title.isEmpty() && content.isEmpty()) {
						_controller->showToast(u"Please enter a title or message content"_q);
						return;
					}
					std::string chatIdStr;
					std::string chatTitleStr;
					if (const auto h = _controller->activeChatCurrent().history()) {
						chatIdStr = std::to_string(h->peer->id.value);
						chatTitleStr = h->peer->name().toUtf8().toStdString();
					}
					::TeleStream::TeleStreamRuntime::instance().addSpecialMessage(
						(title.isEmpty() ? content.left(48) : title).toUtf8().toStdString(),
						"",
						chatIdStr,
						0,
						chatTitleStr,
						(content.isEmpty() ? title : content).toUtf8().toStdString());
					_controller->showToast(u"Pinned to Special Messages"_q);
					box->closeBox();
				});
				box->addButton(rpl::single(u"Cancel"_q), [=] {
					box->closeBox();
				});
			}));
			e->accept();
			return;
		}
		// 4. Card header action buttons (Go-to ↗ / Remove ✕)
		for (const auto &b : _btnHits) {
			if (b.rect.contains(pt) && b.rowIdx >= 0 && b.rowIdx < int(_rows.size())) {
				if (b.btnType == 2) {
					::TeleStream::TeleStreamRuntime::instance().removeSpecialMessage(size_t(b.rowIdx));
					_controller->showToast(u"Removed pinned Special Message"_q);
				} else if (b.btnType == 1 && _rows[b.rowIdx].chatId != 0 && _rows[b.rowIdx].messageId > 0) {
					_controller->showPeerHistory(
						PeerId(_rows[b.rowIdx].chatId),
						Window::SectionShow::Way::Forward,
						MsgId(_rows[b.rowIdx].messageId));
				}
				e->accept();
				return;
			}
		}
		// 5. Clickable #TAG inside pinned message content -> per-chat search!
		for (const auto &t : _tagHits) {
			if (t.rect.contains(pt)) {
				triggerPerChatTagSearch(t.chatId, t.tag);
				e->accept();
				return;
			}
		}
		// Plain card body click intentionally does NOT open any search box!
	}
	Ui::RpWidget::mousePressEvent(e);
}

void TsbSpecialMessagesDock::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QColor bgMain = st::dialogsBg->c;
	const QColor bgHead = st::filterInputInactiveBg->c;
	const QColor bgCard = st::windowBgOver->c;
	const QColor fgMain = st::windowFg->c;
	const QColor fgSub = st::windowSubTextFg->c;
	const QColor accent = st::windowBgActive->c;
	const QColor accentTxt = st::windowActiveTextFg->c;
	const QColor errCol = st::attentionButtonFg->c;
	const QColor borderCol = WithAlpha(st::shadowFg->c, 160);

	p.fillRect(rect(), bgMain);

	// 1. Seamless Top Vertical Drag-Resizer (Option A: zero glowing bar, zero gap, crisp white drag mark)
	const QRect resR = rectResizer();
	p.fillRect(resR, bgHead);
	p.fillRect(0, 0, width(), 1, borderCol);
	{
		const int gripW = std::min(42, std::max(24, width() / 7));
		const QRectF grip((width() - gripW) / 2.0, 2.0, gripW, 2.5);
		QPainterPath gp;
		gp.addRoundedRect(grip, 1.25, 1.25);
		p.fillPath(gp, QColor(255, 255, 255, (_resizing || _hoverResizer) ? 235 : 155));
	}

	// 2. Header bar: 📌 SPECIAL MESSAGES (count)  [+] [▾]
	p.fillRect(0, kResizerH, width(), kHeaderH, bgHead);
	QFont fHead = font();
	fHead.setPixelSize(11);
	fHead.setBold(true);
	p.setFont(fHead);
	p.setPen(accentTxt);
	p.drawText(QRect(10, kResizerH, width() - 74, kHeaderH), Qt::AlignLeft | Qt::AlignVCenter,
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

	_tagHits.clear();
	_btnHits.clear();

	if (_collapsed) return;

	const QRect listArea(0, kResizerH + kHeaderH, width(), std::max(0, height() - (kResizerH + kHeaderH)));
	p.save();
	p.setClipRect(listArea);

	if (_rows.empty()) {
		QFont fEmpty = font();
		fEmpty.setPixelSize(11);
		p.setFont(fEmpty);
		p.setPen(fgSub);
		p.drawText(listArea.adjusted(10, 6, -10, -6),
			Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap,
			u"Right-click any message → Pin to Sidebar, or click +. Drag top bar to resize."_q);
		_contentHeight = 36;
		p.restore();
		return;
	}

	QFont fCardHdr = font();
	fCardHdr.setPixelSize(10);
	fCardHdr.setBold(true);
	QFont fBody = font();
	fBody.setPixelSize(11);
	QFont fTag = fBody;
	fTag.setBold(true);

	const QFontMetrics fmBody(fBody);
	const QFontMetrics fmTag(fTag);
	const int lineH = std::max(16, fmBody.height() + 2);
	const int cardX = 8;
	const int cardW = std::max(120, width() - 18);
	const int textPadX = 10;
	const int maxTextW = std::max(60, cardW - textPadX * 2);

	static const QRegularExpression kHashtagRe(u"(#[\\p{L}\\p{N}_]+)"_q);

	int y = listArea.top() + 6 - _scrollOffset;

	struct TokenDraw {
		QString text;
		bool isTag = false;
		int x = 0;
		int lineIdx = 0;
		int w = 0;
	};

	auto layoutWrappedTokens = [&](const QString &para, int maxW, bool boldBase, std::vector<TokenDraw> &outTokens) -> int {
		const QFontMetrics &fmBase = boldBase ? fmTag : fmBody;
		int curLine = 0, curX = 0;
		int pos = 0;
		while (pos < para.size()) {
			const bool isSpace = para[pos].isSpace();
			int end = pos + 1;
			while (end < para.size() && (para[end].isSpace() == isSpace)) ++end;
			const QString chunk = para.mid(pos, end - pos);
			pos = end;
			if (isSpace) {
				const int sw = fmBase.horizontalAdvance(QChar(' '));
				if (curX > 0 && curX + sw <= maxW) curX += sw;
				continue;
			}
			const auto m = kHashtagRe.match(chunk);
			auto emitSub = [&](const QString &sub, bool isTag) {
				if (sub.isEmpty()) return;
				const int w = isTag ? (fmTag.horizontalAdvance(sub) + 6) : fmBase.horizontalAdvance(sub);
				if (curX > 0 && curX + w > maxW) { ++curLine; curX = 0; }
				outTokens.push_back({ sub, isTag, curX, curLine, w });
				curX += w;
			};
			if (m.hasMatch()) {
				if (m.capturedStart() > 0) emitSub(chunk.left(m.capturedStart()), false);
				emitSub(m.captured(1), true);
				if (m.capturedEnd() < chunk.size()) emitSub(chunk.mid(m.capturedEnd()), false);
			} else {
				emitSub(chunk, false);
			}
		}
		return std::max(1, curLine + 1);
	};

	auto drawTokens = [&](const std::vector<TokenDraw> &tokens, int originX, int originY, uint64 chatId, bool boldBase) {
		for (const auto &tk : tokens) {
			const QRect tr(originX + tk.x, originY + tk.lineIdx * lineH, tk.w, lineH);
			if (tk.isTag) {
				const bool tHov = tr.contains(_hoverPos);
				QPainterPath tp;
				tp.addRoundedRect(QRectF(tr.adjusted(0, 1, 0, -1)), 3.0, 3.0);
				p.fillPath(tp, WithAlpha(accent, tHov ? 85 : 35));
				p.setFont(fTag);
				p.setPen(accentTxt);
				p.drawText(tr, Qt::AlignCenter, tk.text);
				_tagHits.push_back({ tr, tk.text, chatId });
			} else {
				p.setFont(boldBase ? fTag : fBody);
				p.setPen(boldBase ? accentTxt : fgMain);
				p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter, tk.text);
			}
		}
	};

	for (int i = 0; i < int(_rows.size()); ++i) {
		const auto &row = _rows[i];
		const auto blocks = ParseSpecialCardBlocks(row.fullText);

		struct LaidOutBlock {
			bool isTable = false;
			int height = 0;
			std::vector<TokenDraw> paraTokens;
			std::vector<int> colWidths;
			std::vector<int> rowHeights;
			std::vector<bool> rowIsHeader;
			std::vector<std::vector<std::vector<TokenDraw>>> cellTokens;
		};
		std::vector<LaidOutBlock> laidOut;
		int totalBodyH = 0;
		for (const auto &blk : blocks) {
			LaidOutBlock lb;
			lb.isTable = blk.isTable;
			if (blk.isTable) {
				lb.colWidths = ComputeTableColumnWidths(blk, maxTextW, fmBody, fmTag);
				lb.rowHeights.reserve(blk.rows.size());
				lb.rowIsHeader.reserve(blk.rows.size());
				lb.cellTokens.resize(blk.rows.size());
				int tblH = 0;
				for (size_t ri = 0; ri < blk.rows.size(); ++ri) {
					const auto &tr = blk.rows[ri];
					lb.rowIsHeader.push_back(tr.isHeader);
					lb.cellTokens[ri].resize(blk.colCount);
					int maxLines = 1;
					for (int ci = 0; ci < blk.colCount; ++ci) {
						const int cw = std::max(18, lb.colWidths[ci] - 8);
						const int nl = layoutWrappedTokens(tr.cells[ci], cw, tr.isHeader, lb.cellTokens[ri][ci]);
						maxLines = std::max(maxLines, nl);
					}
					const int rh = maxLines * lineH + 6;
					lb.rowHeights.push_back(rh);
					tblH += rh;
				}
				lb.height = tblH + 4;
			} else if (blk.text.trimmed().isEmpty()) {
				lb.height = lineH / 2;
			} else {
				const int nl = layoutWrappedTokens(blk.text, maxTextW, false, lb.paraTokens);
				lb.height = nl * lineH;
			}
			totalBodyH += lb.height;
			laidOut.push_back(std::move(lb));
		}

		const int cardHeaderH = 22;
		const int cardH = cardHeaderH + std::max(lineH, totalBodyH) + 10;
		const QRect cardR(cardX, y, cardW, cardH);

		if (cardR.bottom() >= listArea.top() && cardR.top() <= listArea.bottom()) {
			QPainterPath cp;
			cp.addRoundedRect(QRectF(cardR), 6.0, 6.0);
			p.fillPath(cp, bgCard);
			p.setPen(QPen(borderCol, 1.0));
			p.drawPath(cp);

			// Left accent strip
			QPainterPath ap;
			ap.addRoundedRect(QRectF(cardR.left() + 1, cardR.top() + 4, 3.0, cardR.height() - 8), 1.5, 1.5);
			p.fillPath(ap, accent);

			// Card header: #index + Chat Title on left, ↗ + ✕ on right
			const QRect delR(cardR.right() - 22, cardR.top() + 3, 18, 18);
			const bool delHov = delR.contains(_hoverPos);
			if (delHov) {
				QPainterPath dp; dp.addRoundedRect(QRectF(delR), 4.0, 4.0);
				p.fillPath(dp, WithAlpha(errCol, 65));
			}
			p.setFont(fCardHdr);
			p.setPen(delHov ? fgMain : errCol);
			p.drawText(delR, Qt::AlignCenter, u"✕"_q);
			_btnHits.push_back({ delR, i, 2 });

			int hdrRight = delR.left() - 4;
			if (row.chatId != 0 && row.messageId > 0) {
				const QRect goR(hdrRight - 18, cardR.top() + 3, 18, 18);
				const bool goHov = goR.contains(_hoverPos);
				if (goHov) {
					QPainterPath gp; gp.addRoundedRect(QRectF(goR), 4.0, 4.0);
					p.fillPath(gp, WithAlpha(accent, 65));
				}
				p.setPen(goHov ? fgMain : accentTxt);
				p.drawText(goR, Qt::AlignCenter, u"↗"_q);
				_btnHits.push_back({ goR, i, 1 });
				hdrRight = goR.left() - 4;
			}

			const QString hdrLabel = row.chatTitle.isEmpty()
				? QString("#%1").arg(i + 1)
				: QString("#%1  %2").arg(i + 1).arg(row.chatTitle);
			const int hdrW = std::max(40, hdrRight - (cardR.left() + textPadX));
			QFontMetrics fmHdr(fCardHdr);
			p.setFont(fCardHdr);
			p.setPen(fgSub);
			p.drawText(QRect(cardR.left() + textPadX, cardR.top() + 3, hdrW, 18),
				Qt::AlignLeft | Qt::AlignVCenter,
				fmHdr.elidedText(hdrLabel, Qt::ElideRight, hdrW));

			// Card body: render paragraphs AND native bordered tables with clickable #hashtag spans
			int curBodyY = cardR.top() + cardHeaderH + 2;
			const int originX = cardR.left() + textPadX;
			for (const auto &lb : laidOut) {
				if (!lb.isTable) {
					if (!lb.paraTokens.empty()) {
						drawTokens(lb.paraTokens, originX, curBodyY, row.chatId, false);
					}
					curBodyY += lb.height;
					continue;
				}
				const int tblY = curBodyY + 2;
				const int tblH = lb.height - 4;
				const QRect tblRect(originX, tblY, maxTextW, tblH);
				QPainterPath tpBorder;
				tpBorder.addRoundedRect(QRectF(tblRect), 4.0, 4.0);
				p.fillPath(tpBorder, WithAlpha(bgHead, 165));

				int ry = tblY;
				for (size_t ri = 0; ri < lb.rowHeights.size(); ++ri) {
					const int rh = lb.rowHeights[ri];
					const bool isHdr = lb.rowIsHeader[ri];
					if (isHdr) {
						p.fillRect(QRect(originX, ry, maxTextW, rh), WithAlpha(accent, 45));
					} else if (ri % 2 == 0) {
						p.fillRect(QRect(originX, ry, maxTextW, rh), WithAlpha(bgMain, 90));
					}
					int cx = originX;
					for (size_t ci = 0; ci < lb.colWidths.size(); ++ci) {
						const int cw = lb.colWidths[ci];
						drawTokens(lb.cellTokens[ri][ci], cx + 4, ry + 3, row.chatId, isHdr);
						if (ci + 1 < lb.colWidths.size()) {
							p.setPen(QPen(WithAlpha(borderCol, 120), 1.0));
							p.drawLine(cx + cw, ry, cx + cw, ry + rh);
						}
						cx += cw;
					}
					if (ri + 1 < lb.rowHeights.size()) {
						p.setPen(QPen(WithAlpha(borderCol, 120), 1.0));
						p.drawLine(originX, ry + rh, originX + maxTextW, ry + rh);
					}
					ry += rh;
				}
				p.setPen(QPen(WithAlpha(borderCol, 190), 1.0));
				p.drawPath(tpBorder);
				curBodyY += lb.height;
			}
		}

		y += cardH + 6;
	}

	const int prevContentH = _contentHeight;
	_contentHeight = (y + _scrollOffset) - listArea.top() + 6;
	if (_contentHeight != prevContentH && !_resizing && _customHeight == 0) {
		const auto weakSelf = base::make_weak(this);
		QTimer::singleShot(0, this, [weakSelf] {
			if (const auto dock = weakSelf.get()) {
				dock->updateDockHeight();
				dock->notifyParentRelayout();
			}
		});
	}
	const int maxScroll = std::max(0, _contentHeight - listArea.height());
	if (_scrollOffset > maxScroll) _scrollOffset = maxScroll;

	if (maxScroll > 0) {
		const double ratio = double(listArea.height()) / double(_contentHeight);
		const int thumbH = std::max(20, int(listArea.height() * ratio));
		const int thumbY = listArea.top() + int((double(_scrollOffset) / double(maxScroll)) * (listArea.height() - thumbH));
		QPainterPath sp;
		sp.addRoundedRect(QRectF(width() - 5, thumbY, 3.5, thumbH), 1.75, 1.75);
		p.fillPath(sp, WithAlpha(fgSub, 110));
	}

	p.restore();
}

} // namespace Settings
