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
#include "core/click_handler_types.h"
#include "core/file_utilities.h"
#include "history/view/history_view_cursor_state.h"
#include "base/options.h"
#include "history/view/history_view_element.h"
#include "history/view/history_view_message.h"
#include "ui/chat/chat_style.h"
#include "ui/chat/chat_theme.h"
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
#include "styles/style_window.h"
#include "styles/palette.h"
#include <thread>
#include "ui/painter.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include "telestream/tsb_runtime.hpp"

#include <crl/crl_on_main.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include "base/call_delayed.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/timer.h"
#include "base/unique_qptr.h"
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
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
	base::flat_map<int64, QByteArray> cache;
	std::deque<int64> cacheOrder;
	base::flat_map<int64, std::vector<std::shared_ptr<std::promise<QByteArray>>>> inflight;
	base::flat_set<int64> prefetchedInflight;
	size_t maxCacheParts = 512; // v5.7.12: 64 MiB RAM LRU cache per stream so cached fragments never evict mid-playback
	int64 lastRequestedAligned = -1;
	int sequentialReadsAfterSeek = 0;
	uint64_t cacheHits = 0;
	uint64_t cacheMisses = 0;

	~CloudStreamBridge() {
		if (loader) {
			auto rawLoader = std::shared_ptr<Media::Streaming::Loader>(loader.release());
			auto life = std::make_shared<rpl::lifetime>(std::move(loaderLife));
			crl::on_main(weakSession, [rawLoader, life] {
				if (rawLoader) rawLoader->stop();
			});
		}
	}

	void resetLoaderAndRefreshRefOnMain(bool refreshRef) {
		auto self = shared_from_this();
		crl::on_main(weakSession, [self, refreshRef] {
			if (self->loader) {
				self->loader->stop();
				self->loader.reset();
				self->loaderLife.destroy();
			}
			if (refreshRef) {
				if (const auto session = self->weakSession.get()) {
					if (self->origin) {
						session->api().refreshFileReference(
							self->origin,
							[](const Data::UpdatedFileReferences &) {});
					}
				}
			}
		});
	}

	void cancelStalePartsOnMain(std::vector<int64> staleOffsets) {
		if (staleOffsets.empty()) return;
		auto self = shared_from_this();
		crl::on_main(weakSession, [self, staleOffsets = std::move(staleOffsets)] {
			if (!self->loader) return;
			for (int64 off : staleOffsets) {
				self->loader->cancel(off);
			}
		});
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
						::TeleStream::TeleStreamRuntime::instance().hub().log_module(
							"WARN", "CACHE_IO",
							"loader_failed_offset doc=" + std::to_string(self->docId) + " -> resetting loader & preserving cache");
						self->failAllInflight();
						self->resetLoaderAndRefreshRefOnMain(true);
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
		// v5.7.12: Up to 3 resilient attempts per chunk; preserves all cached parts across loader/ref recovery!
		for (int attempt = 0; attempt < 3; ++attempt) {
			std::future<QByteArray> fut;
			std::vector<int64> toSchedule;
			std::vector<int64> toCancel;
			{
				std::lock_guard<std::mutex> lk(mu);
				maxCacheParts = std::max<size_t>(512, size_t(prefetchCount) * 16);
				const bool isSeekJump = (attempt == 0) && (lastRequestedAligned >= 0)
					&& (std::abs(aligned - lastRequestedAligned) > int64(2 * kPart));
				if (isSeekJump) {
					sequentialReadsAfterSeek = 0;
					for (auto pit = prefetchedInflight.begin(); pit != prefetchedInflight.end(); ) {
						const int64 staleOff = *pit;
						if ((staleOff < aligned || staleOff > aligned + int64(2 * kPart))
							&& inflight.find(staleOff) == inflight.end()) {
							toCancel.push_back(staleOff);
							pit = prefetchedInflight.erase(pit);
						} else {
							++pit;
						}
					}
				} else if (attempt == 0 && lastRequestedAligned >= 0) {
					sequentialReadsAfterSeek = std::min(sequentialReadsAfterSeek + 1, 16);
				}
				lastRequestedAligned = aligned;
				const int effectivePrefetch = (sequentialReadsAfterSeek < 2)
					? std::min(4, prefetchCount)
					: prefetchCount;
				auto cit = cache.find(aligned);
				if (cit != cache.end() && !cit->second.isEmpty()) {
					partData = cit->second;
					++cacheHits;
				} else {
					++cacheMisses;
					auto prom = std::make_shared<std::promise<QByteArray>>();
					fut = prom->get_future();
					auto &waiters = inflight[aligned];
					if (attempt > 0 || (waiters.empty() && prefetchedInflight.find(aligned) == prefetchedInflight.end())) {
						prefetchedInflight.insert(aligned);
						toSchedule.push_back(aligned);
					}
					waiters.push_back(std::move(prom));
				}
				// Parallel lookahead prefetch of next stream_prefetch_chunks parts to saturate download link!
				for (int k = 1; k <= effectivePrefetch; ++k) {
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

			if (!toCancel.empty()) {
				cancelStalePartsOnMain(std::move(toCancel));
			}
			if (!toSchedule.empty()) {
				schedulePartsOnMain(std::move(toSchedule));
			}

			if (!partData.isEmpty()) {
				break;
			}
			if (fut.valid()) {
				if (fut.wait_for(std::chrono::seconds(10)) == std::future_status::ready) {
					partData = fut.get();
					if (!partData.isEmpty()) break;
				} else {
					std::lock_guard<std::mutex> lk(mu);
					prefetchedInflight.erase(aligned);
					inflight.erase(aligned);
				}
			}
			::TeleStream::TeleStreamRuntime::instance().hub().log_module(
				"WARN", "CACHE_IO",
				"chunk_retry attempt=" + std::to_string(attempt + 1)
				+ " doc=" + std::to_string(docId)
				+ " aligned=" + std::to_string(aligned)
				+ " cache_parts=" + std::to_string(cache.size()));
			if (attempt < 2) {
				resetLoaderAndRefreshRefOnMain(attempt == 0);
				std::this_thread::sleep_for(std::chrono::milliseconds(300 * (attempt + 1)));
			}
		}

		if (partData.isEmpty() || innerOff >= size_t(partData.size())) {
			return {};
		}
		std::string out;
		const size_t firstAvail = size_t(partData.size()) - innerOff;
		const size_t firstTake = std::min(length, firstAvail);
		out.append(partData.constData() + innerOff, firstTake);

		// Coalesce ONLY full contiguous prefetched parts already warm in RAM cache (prevents partial-part corruption)
		const size_t expectedFirstPartLen = (totalSize > 0 && uint64_t(aligned) < totalSize)
			? size_t(std::min<uint64_t>(kPart, totalSize - uint64_t(aligned)))
			: size_t(kPart);
		if (out.size() < length && firstTake == firstAvail && size_t(partData.size()) == expectedFirstPartLen) {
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
			constexpr uint64_t kPartLen = uint64_t(Media::Streaming::Loader::kPartSize);
			const size_t expectedLen = (totalSize > 0 && offset >= 0 && uint64_t(offset) < totalSize)
				? size_t(std::min<uint64_t>(kPartLen, totalSize - uint64_t(offset)))
				: 0;
			const bool lenValid = !bytes.isEmpty() && (expectedLen == 0 || size_t(bytes.size()) == expectedLen);
			if (lenValid) {
				if (cache.find(offset) == cache.end()) {
					cacheOrder.push_back(offset);
					while (cacheOrder.size() > maxCacheParts) {
						cache.erase(cacheOrder.front());
						cacheOrder.pop_front();
					}
				}
				cache[offset] = bytes;
			} else if (!bytes.isEmpty()) {
				::TeleStream::TeleStreamRuntime::instance().hub().log_module(
					"WARN", "CACHE_IO",
					"reject_short_part offset=" + std::to_string(offset)
					+ " got=" + std::to_string(bytes.size())
					+ " expected=" + std::to_string(expectedLen));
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
		_timer.setCallback([=] {
			_animPhase = (_animPhase + 1) % 60;
			refreshData();
			update();
		});
		_timer.callEach(180);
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
	base::Timer _timer;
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
	_pollTimer.setCallback([=] {
		pollRuntime();
	});
	_pollTimer.callEach(300);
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

// ============================================================================
// 100% Native 1:1 HistoryView::Element Host for TsbSpecialMessagesDock
// Renders the actual original HistoryItem* via item->createView(delegate) so
// RichPage tables (light/dark zebra rows, colspan headers like "Later Amendments",
// bold/italic/underline/monospace), click-to-copy code spans, drag text selection,
// Ctrl+C copy, right-click context menu, and per-chat #hashtag clicks are 100%
// identical to the source chat/channel/group.
// ============================================================================
namespace {

class SpecialPinElementDelegate final : public HistoryView::SimpleElementDelegate {
public:
	SpecialPinElementDelegate(
		not_null<Window::SessionController*> controller,
		Fn<void()> update)
	: SimpleElementDelegate(controller, std::move(update)) {
	}

	HistoryView::Context elementContext() override {
		return HistoryView::Context::History;
	}

	HistoryView::ElementChatMode elementChatMode() override {
		return HistoryView::ElementChatMode::Narrow;
	}

	void elementSearchInList(
			const QString &query,
			const FullMsgId &context) override {
		if (const auto peer = controller()->session().data().peerLoaded(context.peer)) {
			controller()->searchMessages(query, peer->owner().history(peer));
		} else {
			controller()->searchMessages(query, Dialogs::Key());
		}
	}
};

class SpecialDockNativeState final : public QObject {
public:
	struct NativeRowView {
		HistoryItem *item = nullptr;
		std::unique_ptr<HistoryView::Element> view;
		int lastWidth = 0;
		QRect viewRect;
	};

	SpecialDockNativeState(
		not_null<TsbSpecialMessagesDock*> dock,
		not_null<Window::SessionController*> controller)
	: QObject(dock)
	, _dock(dock)
	, _controller(controller)
	, _chatStyle(std::make_unique<Ui::ChatStyle>(
		controller->session().colorIndicesValue()))
	, _delegate(std::make_unique<SpecialPinElementDelegate>(
		controller,
		[dock = dock.get()] { dock->update(); })) {
		setObjectName(u"sg_special_dock_native_state"_q);
		if (const auto theme = _controller->defaultChatTheme()) {
			_chatStyle->apply(theme.get());
		}
		style::PaletteChanged() | rpl::on_next([=] {
			if (const auto theme = _controller->defaultChatTheme()) {
				_chatStyle->apply(theme.get());
			}
			for (auto &v : _views) {
				v.lastWidth = 0;
			}
			_dock->update();
		}, _lifetime);

		auto &data = _controller->session().data();
		data.itemRemoved() | rpl::on_next([=](not_null<const HistoryItem*> item) {
			bool touched = false;
			for (int i = 0; i < int(_views.size()); ++i) {
				if (_views[i].item == item.get()) {
					_views[i].view.reset();
					_views[i].item = nullptr;
					_views[i].lastWidth = 0;
					_views[i].viewRect = QRect();
					if (_selRowIdx == i) {
						clearSelection();
					}
					touched = true;
				}
			}
			if (touched) {
				_dock->update();
			}
		}, _lifetime);

		data.itemViewRefreshRequest() | rpl::on_next([=](not_null<const HistoryItem*> item) {
			for (auto &v : _views) {
				if (v.item == item.get()) {
					v.view.reset();
					v.view = v.item->createView(_delegate.get());
					v.lastWidth = 0;
					_dock->refreshEntries();
					break;
				}
			}
		}, _lifetime);

		data.itemResizeRequest() | rpl::on_next([=](not_null<const HistoryItem*> item) {
			for (auto &v : _views) {
				if (v.item == item.get()) {
					v.lastWidth = 0;
					_dock->refreshEntries();
					break;
				}
			}
		}, _lifetime);

		data.itemRepaintRequest() | rpl::on_next([=](not_null<const HistoryItem*> item) {
			for (const auto &v : _views) {
				if (v.item == item.get()) {
					_dock->update();
					break;
				}
			}
		}, _lifetime);

		_dock->installEventFilter(this);
	}

	~SpecialDockNativeState() override {
		// Explicitly destroy Element views BEFORE _delegate and _chatStyle.
		_views.clear();
		_pressedLink = nullptr;
	}

	template <typename RowsVec>
	void syncViews(const RowsVec &rows, int viewWidth) {
		const int n = int(rows.size());
		if (int(_views.size()) != n) {
			_views.resize(size_t(n));
			if (_selRowIdx >= n) {
				clearSelection();
			}
		}
		auto &data = _controller->session().data();
		for (int i = 0; i < n; ++i) {
			const auto &r = rows[i];
			HistoryItem *item = (r.chatId != 0 && r.messageId > 0)
				? data.message(PeerId(r.chatId), MsgId(r.messageId))
				: nullptr;
			auto &v = _views[i];
			if (v.item != item) {
				v.view.reset();
				v.item = item;
				v.lastWidth = 0;
				v.viewRect = QRect();
				if (item) {
					v.view = item->createView(_delegate.get());
					if (v.view) {
						::TeleStream::TeleStreamRuntime::instance().hub().log_module(
							"INFO", "SPECIAL",
							"Attached native 1:1 HistoryView::Element for pin #" + std::to_string(i)
							+ " peer=" + std::to_string(r.chatId)
							+ " msgId=" + std::to_string(r.messageId));
					}
				}
				if (_selRowIdx == i) {
					clearSelection();
				}
			}
			if (v.view && viewWidth > 80 && v.lastWidth != viewWidth) {
				auto &unlimitedOpt = base::options::lookup<bool>(
					HistoryView::kOptionUnlimitedMessageWidth);
				const bool prevUnlimited = unlimitedOpt.value();
				if (!prevUnlimited) {
					unlimitedOpt.set(true);
				}
				v.view->resizeGetHeight(viewWidth);
				if (!prevUnlimited) {
					unlimitedOpt.set(false);
				}
				v.lastWidth = viewWidth;
			}
		}
	}

	[[nodiscard]] NativeRowView *rowAt(int i) {
		return (i >= 0 && i < int(_views.size())) ? &_views[i] : nullptr;
	}

	[[nodiscard]] bool hasView(int i) const {
		return (i >= 0 && i < int(_views.size()) && _views[i].view != nullptr);
	}

	[[nodiscard]] int viewHeight(int i) const {
		return hasView(i) ? _views[i].view->height() : 0;
	}

	void paintRow(
			QPainter &p,
			int rowIdx,
			const QRect &viewRect,
			const QRect &listArea) {
		if (!hasView(rowIdx)) {
			return;
		}
		auto &v = _views[rowIdx];
		v.viewRect = viewRect;
		const auto theme = _controller->defaultChatTheme();
		if (!theme) {
			return;
		}
		_chatStyle->apply(theme.get());
		const QRect localArea(0, 0, viewRect.width(), viewRect.height());
		const QRect localClip = listArea.translated(-viewRect.topLeft()).intersected(localArea);
		if (localClip.isEmpty()) {
			return;
		}
		auto ctx = theme->preparePaintContext(
			_chatStyle.get(),
			localArea,
			localArea,
			localClip,
			_controller->isGifPausedAtLeastFor(Window::GifPauseReason::Layer));
		ctx.outbg = v.view->hasOutLayout();
		if (_selRowIdx == rowIdx && !_selection.empty()) {
			ctx = ctx.withSelectionState(
				_selection.flatSelection(),
				false,
				&_selection);
		}
		p.save();
		p.setClipRect(listArea, Qt::IntersectClip);
		p.translate(viewRect.topLeft());
		v.view->draw(p, ctx);
		p.restore();
	}

	void clearSelection() {
		_selRowIdx = -1;
		_selection = {};
		_dragAnchor = {};
	}

	[[nodiscard]] bool copySelectionToClipboard() const {
		if (_selRowIdx < 0 || _selRowIdx >= int(_views.size()) || _selection.empty()) {
			return false;
		}
		const auto &v = _views[_selRowIdx];
		if (!v.view) {
			return false;
		}
		const auto mime = v.view->selectedText(_selection);
		if (mime.rich.text.isEmpty()) {
			return false;
		}
		if (auto *cb = QGuiApplication::clipboard()) {
			cb->setText(mime.rich.text);
			return true;
		}
		return false;
	}

	[[nodiscard]] ClickHandlerContext makeClickContext(const NativeRowView &v) const {
		ClickHandlerContext ctx;
		if (v.item) {
			ctx.itemId = v.item->fullId();
			ctx.exactItemId = v.item->fullId();
			ctx.peer = v.item->history()->peer;
		}
		ctx.elementDelegate = [d = _delegate.get()]() -> HistoryView::ElementDelegate* {
			return d;
		};
		ctx.sessionWindow = base::make_weak(_controller);
		ctx.show = _controller->uiShow();
		return ctx;
	}

	int hitRowAt(const QPoint &pt, const QRect &listArea) const {
		if (!listArea.contains(pt)) {
			return -1;
		}
		for (int i = 0; i < int(_views.size()); ++i) {
			if (_views[i].view && _views[i].viewRect.contains(pt)) {
				return i;
			}
		}
		return -1;
	}

	bool handleMousePress(const QPoint &pt, const QRect &listArea, Qt::MouseButton btn) {
		if (btn != Qt::LeftButton) {
			return false;
		}
		const int idx = hitRowAt(pt, listArea);
		if (idx < 0) {
			if (!_selection.empty()) {
				clearSelection();
				_dock->update();
			}
			return false;
		}
		_dock->setFocus(Qt::MouseFocusReason);
		auto &v = _views[idx];
		const QPoint localPt = pt - v.viewRect.topLeft();
		HistoryView::StateRequest req;
		req.flags = Ui::Text::StateRequest::Flag::LookupSymbol
			| Ui::Text::StateRequest::Flag::LookupLink;
		if (_selRowIdx != idx || !_selection.empty()) {
			clearSelection();
		}
		_dragAnchor = v.view->textState(localPt, req);
		_pressedLink = _dragAnchor.link;
		_mouseDown = true;
		_dragging = false;
		_pressPos = pt;
		_pressRowIdx = idx;
		(void)ClickHandler::pressed();
		v.view->updatePressed(localPt);
		_dock->update();
		return true;
	}

	bool handleMouseMove(const QPoint &pt, const QRect &listArea, QCursor &outCursor) {
		if (_mouseDown && _pressRowIdx >= 0 && _pressRowIdx < int(_views.size()) && _views[_pressRowIdx].view) {
			auto &v = _views[_pressRowIdx];
			if (!_dragging && (pt - _pressPos).manhattanLength() >= 4) {
				_dragging = true;
				_pressedLink = nullptr;
			}
			if (_dragging) {
				const QPoint localPt = pt - v.viewRect.topLeft();
				HistoryView::StateRequest req;
				req.flags = Ui::Text::StateRequest::Flag::LookupSymbol
					| Ui::Text::StateRequest::Flag::LookupLink;
				const auto cur = v.view->textState(localPt, req);
				_selRowIdx = _pressRowIdx;
				_selection = v.view->selectionFromStates(
					_dragAnchor,
					cur,
					TextSelectType::Letters);
				outCursor = style::cur_text;
				_dock->update();
				return true;
			}
		}
		const int idx = hitRowAt(pt, listArea);
		if (idx < 0) {
			ClickHandler::clearActive();
			return false;
		}
		auto &v = _views[idx];
		const QPoint localPt = pt - v.viewRect.topLeft();
		HistoryView::StateRequest req;
		req.flags = Ui::Text::StateRequest::Flag::LookupLink
			| Ui::Text::StateRequest::Flag::LookupSymbol;
		const auto st = v.view->textState(localPt, req);
		ClickHandler::setActive(st.link, v.view.get());
		if (st.link) {
			outCursor = style::cur_pointer;
		} else if (st.cursor == HistoryView::CursorState::Text) {
			outCursor = style::cur_text;
		} else {
			outCursor = style::cur_default;
		}
		return true;
	}

	bool handleMouseRelease(const QPoint &pt, const QRect &listArea, Qt::MouseButton btn) {
		if (!_mouseDown || btn != Qt::LeftButton) {
			return false;
		}
		const bool wasDragging = _dragging;
		const int rowIdx = _pressRowIdx;
		const auto link = _pressedLink;
		_mouseDown = false;
		_dragging = false;
		_pressRowIdx = -1;
		_pressedLink = nullptr;

		if (rowIdx >= 0 && rowIdx < int(_views.size()) && _views[rowIdx].view) {
			auto &v = _views[rowIdx];
			v.view->updatePressed(QPoint(-1, -1));
			if (!wasDragging && link && listArea.contains(pt)) {
				const auto ctx = makeClickContext(v);
				ActivateClickHandler(
					_dock,
					link,
					ClickContext{
						.button = Qt::LeftButton,
						.other = QVariant::fromValue(ctx),
					});
			}
		}
		_dock->update();
		return true;
	}

	bool handleDoubleClick(const QPoint &pt, const QRect &listArea, Qt::MouseButton btn) {
		if (btn != Qt::LeftButton) {
			return false;
		}
		const int idx = hitRowAt(pt, listArea);
		if (idx < 0) {
			return false;
		}
		auto &v = _views[idx];
		const QPoint localPt = pt - v.viewRect.topLeft();
		HistoryView::StateRequest req;
		req.flags = Ui::Text::StateRequest::Flag::LookupSymbol
			| Ui::Text::StateRequest::Flag::LookupLink;
		const auto st = v.view->textState(localPt, req);
		_selRowIdx = idx;
		_selection = v.view->selectionFromStates(st, st, TextSelectType::Words);
		_dock->update();
		return true;
	}

	void handleLeave() {
		if (!_mouseDown) {
			ClickHandler::clearActive();
		}
	}

	bool eventFilter(QObject *obj, QEvent *ev) override {
		if (obj != _dock) {
			return QObject::eventFilter(obj, ev);
		}
		if (ev->type() == QEvent::KeyPress) {
			const auto *ke = static_cast<QKeyEvent*>(ev);
			if (ke->matches(QKeySequence::Copy) && copySelectionToClipboard()) {
				ev->accept();
				return true;
			}
			if (ke->key() == Qt::Key_Escape && !_selection.empty()) {
				clearSelection();
				_dock->update();
				ev->accept();
				return true;
			}
		} else if (ev->type() == QEvent::ContextMenu) {
			const auto *ce = static_cast<QContextMenuEvent*>(ev);
			const QPoint pt = ce->pos();
			for (int i = 0; i < int(_views.size()); ++i) {
				auto &v = _views[i];
				if (!v.view || !v.viewRect.contains(pt)) {
					continue;
				}
				const QPoint localPt = pt - v.viewRect.topLeft();
				HistoryView::StateRequest req;
				req.flags = Ui::Text::StateRequest::Flag::LookupLink
					| Ui::Text::StateRequest::Flag::LookupSymbol;
				const auto st = v.view->textState(localPt, req);

				_contextMenu = base::make_unique_q<Ui::PopupMenu>(
					_dock,
					st::popupMenuWithIcons);
				if (_selRowIdx == i && !_selection.empty()) {
					_contextMenu->addAction(u"Copy Selected Text"_q, [this] {
						copySelectionToClipboard();
					}, &st::menuIconCopy);
				}
				if (st.link) {
					const QString copyTxt = st.link->copyToClipboardText();
					if (!copyTxt.isEmpty()) {
						const QString label = st.link->copyToClipboardContextItemText();
						_contextMenu->addAction(label.isEmpty() ? u"Copy"_q : label, [copyTxt] {
							if (auto *cb = QGuiApplication::clipboard()) {
								cb->setText(copyTxt);
							}
						}, &st::menuIconCopy);
					}
				}
				if (v.item) {
					const auto peerId = v.item->history()->peer->id;
					const auto msgId = v.item->id;
					_contextMenu->addAction(u"Go to Original Message"_q, [this, peerId, msgId] {
						_controller->showPeerHistory(
							peerId,
							Window::SectionShow::Way::Forward,
							msgId);
					}, &st::menuIconShowInChat);
					_contextMenu->addAction(u"Unpin from Special Messages"_q, [this, i] {
						::TeleStream::TeleStreamRuntime::instance().removeSpecialMessage(size_t(i));
						_controller->showToast(u"Removed pinned Special Message"_q);
						_dock->refreshEntries();
					}, &st::menuIconUnpin);
				}
				if (!_contextMenu->empty()) {
					_contextMenu->popup(ce->globalPos());
					ev->accept();
					return true;
				}
			}
		}
		return QObject::eventFilter(obj, ev);
	}

private:
	not_null<TsbSpecialMessagesDock*> _dock;
	base::unique_qptr<Ui::PopupMenu> _contextMenu;
	not_null<Window::SessionController*> _controller;
	std::unique_ptr<Ui::ChatStyle> _chatStyle;
	std::unique_ptr<SpecialPinElementDelegate> _delegate;
	std::vector<NativeRowView> _views;
	int _selRowIdx = -1;
	HistoryView::TextState _dragAnchor;
	HistoryView::MessageSelection _selection;
	bool _mouseDown = false;
	bool _dragging = false;
	QPoint _pressPos;
	int _pressRowIdx = -1;
	ClickHandlerPtr _pressedLink;
	rpl::lifetime _lifetime;
};

static SpecialDockNativeState *GetNativeState(const TsbSpecialMessagesDock *dock) {
	return static_cast<SpecialDockNativeState*>(dock->findChild<QObject*>(u"sg_special_dock_native_state"_q, Qt::FindDirectChildrenOnly));
}

} // namespace

TsbSpecialMessagesDock::TsbSpecialMessagesDock(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Ui::RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	setFocusPolicy(Qt::ClickFocus);
	new SpecialDockNativeState(this, _controller);
	_customHeight = ::TeleStream::TeleStreamRuntime::instance().specialPaneHeight();
	refreshEntries();
	_pollTimer.setCallback([=] {
		pollSpecialMessages();
	});
	_pollTimer.callEach(250);
	// Fast progressive hydration probes (150ms, 450ms, 1000ms, 2000ms, 4000ms) so newly-opened
	// sessions hydrate any un-cached RichPage pin near-instantaneously once peer data loads.
	const auto weakBoot = base::make_weak(this);
	for (const int delayMs : { 150, 450, 1000, 2000, 4000 }) {
		base::call_delayed(delayMs, this, [weakBoot] {
			if (const auto dock = weakBoot.get()) {
				dock->refreshEntries();
			}
		});
	}
}

void TsbSpecialMessagesDock::pollSpecialMessages() {
	const auto rev = ::TeleStream::TeleStreamRuntime::instance().specialMessagesRevision();
	if (rev != _lastRevision) {
		_lastRevision = rev;
		refreshEntries();
		notifyParentRelayout();
		return;
	}
	if (_rows.empty()) {
		return;
	}
	auto *native = GetNativeState(this);
	auto &session = _controller->session();
	bool needsNativeRefresh = false;
	for (int i = 0; i < int(_rows.size()); ++i) {
		const auto &r = _rows[i];
		if (r.chatId == 0 || r.messageId <= 0) {
			continue;
		}
		if (native && native->hasView(i)) {
			continue;
		}
		const FullMsgId fid(PeerId(r.chatId), MsgId(r.messageId));
		if (session.data().message(fid)) {
			needsNativeRefresh = true;
			break;
		}
		const uint64_t reqKey = (r.chatId << 24) ^ uint64_t(r.messageId);
		if (_hydrateRequested.find(reqKey) == _hydrateRequested.end()
			&& session.data().peerLoaded(PeerId(r.chatId))) {
			needsNativeRefresh = true;
			break;
		}
	}
	if (needsNativeRefresh) {
		refreshEntries();
		notifyParentRelayout();
	}
}

static constexpr auto kSgRichMarker = "\n[[SG_RICH_V1]]";

static QString SanitizeTableCell(const QString &raw) {
	QString s = raw;
	s.replace(QChar('\r'), QChar(' '));
	s.replace(QChar('\n'), QChar(' '));
	s.replace(QChar('|'), QChar(0x00A6));
	return s.simplified();
}

enum SgStyleBit : uint32_t {
	kStyleNone      = 0,
	kStyleBold      = 1u << 0,
	kStyleItalic    = 1u << 1,
	kStyleUnderline = 1u << 2,
	kStyleStrike    = 1u << 3,
	kStyleCode      = 1u << 4,
	kStyleHashtag   = 1u << 5,
	kStyleLink      = 1u << 6,
};

struct SgStyleSpan {
	int offset = 0;
	int length = 0;
	uint32_t bits = 0;
};

struct SgRichRun {
	QString text;
	std::vector<SgStyleSpan> spans;
	bool hasExplicitEntities = false;
};

static QJsonObject SerializeTextWithEntities(const TextWithEntities &twe) {
	QJsonObject obj;
	obj[u"t"_q] = twe.text;
	QJsonArray ents;
	for (const auto &ent : twe.entities) {
		uint32_t bit = 0;
		switch (ent.type()) {
		case EntityType::Bold:      bit = kStyleBold; break;
		case EntityType::Italic:    bit = kStyleItalic; break;
		case EntityType::Underline: bit = kStyleUnderline; break;
		case EntityType::StrikeOut: bit = kStyleStrike; break;
		case EntityType::Code:
		case EntityType::Pre:       bit = kStyleCode; break;
		case EntityType::Hashtag:   bit = kStyleHashtag; break;
		case EntityType::Url:
		case EntityType::CustomUrl:
		case EntityType::Mention:   bit = kStyleLink; break;
		default: break;
		}
		if (bit != 0 && ent.length() > 0) {
			QJsonArray a;
			a.append(ent.offset());
			a.append(ent.length());
			a.append(int(bit));
			ents.append(a);
		}
	}
	if (!ents.isEmpty()) {
		obj[u"e"_q] = ents;
	}
	return obj;
}

static SgRichRun DeserializeRichRun(const QJsonObject &obj) {
	SgRichRun run;
	run.text = obj.value(u"t"_q).toString();
	const auto ents = obj.value(u"e"_q).toArray();
	if (!ents.isEmpty()) {
		run.hasExplicitEntities = true;
		for (const auto &v : ents) {
			const auto a = v.toArray();
			if (a.size() >= 3) {
				run.spans.push_back({ a[0].toInt(), a[1].toInt(), uint32_t(a[2].toInt()) });
			}
		}
	}
	return run;
}

static int AlignToInt(Iv::RichPage::TableAlignment a) {
	switch (a) {
	case Iv::RichPage::TableAlignment::Center: return 1;
	case Iv::RichPage::TableAlignment::Right:  return 2;
	default: return 0;
	}
}

static void AppendRichPageBlocks(
		const std::vector<Iv::RichPage::Block> &blocks,
		QStringList &plainLines,
		QJsonArray &jsonBlocks) {
	using Kind = Iv::RichPage::BlockKind;
	for (const auto &b : blocks) {
		switch (b.kind) {
		case Kind::Table: {
			if (!b.text.text.text.trimmed().isEmpty()) {
				plainLines.push_back(b.text.text.text.trimmed());
				QJsonObject titleBlk;
				titleBlk[u"k"_q] = u"title"_q;
				titleBlk[u"a"_q] = 1; // Centered above table (1:1 with Telegram Iv table title)
				titleBlk[u"r"_q] = SerializeTextWithEntities(b.text.text);
				jsonBlocks.append(titleBlk);
			}
			QJsonObject tblBlk;
			tblBlk[u"k"_q] = u"table"_q;
			tblBlk[u"bd"_q] = b.bordered;
			tblBlk[u"st"_q] = b.striped;
			tblBlk[u"cp"_q] = b.compact;
			QJsonArray rowsArr;
			bool emittedHeaderSep = false;
			for (size_t ri = 0; ri < b.tableRows.size(); ++ri) {
				const auto &tr = b.tableRows[ri];
				QStringList cellTexts;
				bool rowIsHeader = false;
				QJsonArray cellsArr;
				for (const auto &cell : tr.cells) {
					cellTexts.push_back(SanitizeTableCell(cell.text.text.text));
					if (cell.header) rowIsHeader = true;
					QJsonObject co;
					co[u"r"_q] = SerializeTextWithEntities(cell.text.text);
					co[u"h"_q] = cell.header;
					co[u"a"_q] = AlignToInt(cell.alignment);
					cellsArr.append(co);
				}
				if (cellTexts.isEmpty()) continue;
				QJsonObject ro;
				ro[u"h"_q] = rowIsHeader || (ri == 0 && b.tableRows.size() > 1);
				ro[u"c"_q] = cellsArr;
				rowsArr.append(ro);

				plainLines.push_back(u"| "_q + cellTexts.join(u" | "_q) + u" |"_q);
				if (!emittedHeaderSep && (rowIsHeader || ri == 0) && b.tableRows.size() > 1) {
					QStringList seps;
					for (int ci = 0; ci < cellTexts.size(); ++ci) seps.push_back(u"---"_q);
					plainLines.push_back(u"| "_q + seps.join(u" | "_q) + u" |"_q);
					emittedHeaderSep = true;
				}
			}
			if (!rowsArr.isEmpty()) {
				tblBlk[u"rows"_q] = rowsArr;
				jsonBlocks.append(tblBlk);
			}
			if (!b.caption.text.text.trimmed().isEmpty()) {
				plainLines.push_back(b.caption.text.text.trimmed());
				QJsonObject capBlk;
				capBlk[u"k"_q] = u"para"_q;
				capBlk[u"a"_q] = 0;
				capBlk[u"r"_q] = SerializeTextWithEntities(b.caption.text);
				jsonBlocks.append(capBlk);
			}
			break;
		}
		case Kind::Heading: {
			const QString txt = b.text.text.text.trimmed();
			if (!txt.isEmpty()) {
				plainLines.push_back(txt);
				QJsonObject hb;
				hb[u"k"_q] = u"title"_q;
				hb[u"a"_q] = 1;
				hb[u"r"_q] = SerializeTextWithEntities(b.text.text);
				jsonBlocks.append(hb);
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
				if (!txt.isEmpty()) {
					plainLines.push_back(prefix + txt);
					TextWithEntities prefixed = li.text.text;
					prefixed.text = prefix + prefixed.text;
					for (auto &ent : prefixed.entities) {
						ent.shiftRight(prefix.size());
					}
					QJsonObject pb;
					pb[u"k"_q] = u"para"_q;
					pb[u"a"_q] = 0;
					pb[u"r"_q] = SerializeTextWithEntities(prefixed);
					jsonBlocks.append(pb);
				}
				if (!li.blocks.empty()) AppendRichPageBlocks(li.blocks, plainLines, jsonBlocks);
			}
			break;
		}
		default: {
			const QString txt = b.text.text.text.trimmed();
			if (!txt.isEmpty()) {
				plainLines.push_back(txt);
				QJsonObject pb;
				pb[u"k"_q] = u"para"_q;
				pb[u"a"_q] = 0;
				pb[u"r"_q] = SerializeTextWithEntities(b.text.text);
				jsonBlocks.append(pb);
			}
			if (!b.blocks.empty()) AppendRichPageBlocks(b.blocks, plainLines, jsonBlocks);
			const QString cap = b.caption.text.text.trimmed();
			if (!cap.isEmpty() && cap != txt) {
				plainLines.push_back(cap);
				QJsonObject cb;
				cb[u"k"_q] = u"para"_q;
				cb[u"a"_q] = 0;
				cb[u"r"_q] = SerializeTextWithEntities(b.caption.text);
				jsonBlocks.append(cb);
			}
			break;
		}
		}
	}
}

struct DockTableCell {
	SgRichRun run;
	bool isHeader = false;
	int align = 0; // 0=Left, 1=Center, 2=Right
};

struct DockParsedTableRow {
	std::vector<DockTableCell> cells;
	bool isHeader = false;
};

struct DockContentBlock {
	bool isTable = false;
	bool isTitle = false;
	bool bordered = true;
	bool striped = true;
	int align = 0; // 0=Left, 1=Center, 2=Right
	SgRichRun run;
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
	const QString marker = QString::fromLatin1(kSgRichMarker);
	const int mPos = fullText.indexOf(marker);
	if (mPos >= 0) {
		const QByteArray rawJson = fullText.mid(mPos + marker.size()).trimmed().toUtf8();
		const auto doc = QJsonDocument::fromJson(rawJson);
		if (doc.isArray()) {
			for (const auto &v : doc.array()) {
				const auto obj = v.toObject();
				const QString kind = obj.value(u"k"_q).toString();
				if (kind == u"table"_q) {
					DockContentBlock tbl;
					tbl.isTable = true;
					tbl.bordered = obj.value(u"bd"_q).toBool(true);
					tbl.striped = obj.value(u"st"_q).toBool(true);
					for (const auto &rv : obj.value(u"rows"_q).toArray()) {
						const auto ro = rv.toObject();
						DockParsedTableRow r;
						r.isHeader = ro.value(u"h"_q).toBool(false);
						for (const auto &cv : ro.value(u"c"_q).toArray()) {
							const auto co = cv.toObject();
							DockTableCell c;
							c.run = DeserializeRichRun(co.value(u"r"_q).toObject());
							c.isHeader = co.value(u"h"_q).toBool(r.isHeader);
							c.align = co.value(u"a"_q).toInt(c.isHeader ? 1 : 0);
							r.cells.push_back(std::move(c));
						}
						tbl.colCount = std::max(tbl.colCount, int(r.cells.size()));
						tbl.rows.push_back(std::move(r));
					}
					if (!tbl.rows.empty() && tbl.colCount > 0) {
						for (auto &r : tbl.rows) {
							while (int(r.cells.size()) < tbl.colCount) {
								r.cells.push_back(DockTableCell{});
							}
						}
						blocks.push_back(std::move(tbl));
					}
				} else {
					DockContentBlock pb;
					pb.isTable = false;
					pb.isTitle = (kind == u"title"_q);
					pb.align = obj.value(u"a"_q).toInt(pb.isTitle ? 1 : 0);
					pb.run = DeserializeRichRun(obj.value(u"r"_q).toObject());
					blocks.push_back(std::move(pb));
				}
			}
			if (!blocks.empty()) {
				return blocks;
			}
		}
	}

	// Fallback plain-text / Markdown pipe-table parser for legacy or manual pins
	const QString plain = (mPos >= 0) ? fullText.left(mPos) : fullText;
	const QStringList lines = plain.split(QChar('\n'));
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
				r.isHeader = (dataIdx == 0);
				for (const auto &cs : cells) {
					DockTableCell c;
					c.run.text = cs;
					c.isHeader = r.isHeader;
					c.align = r.isHeader ? 1 : 0;
					r.cells.push_back(std::move(c));
				}
				tbl.colCount = std::max(tbl.colCount, int(r.cells.size()));
				tbl.rows.push_back(std::move(r));
				++dataIdx;
				++i;
			}
			if (!tbl.rows.empty() && tbl.colCount > 0) {
				for (auto &r : tbl.rows) {
					while (int(r.cells.size()) < tbl.colCount) r.cells.push_back(DockTableCell{});
				}
				blocks.push_back(std::move(tbl));
			}
		} else {
			DockContentBlock para;
			para.isTable = false;
			para.run.text = lines[i];
			blocks.push_back(std::move(para));
			++i;
		}
	}
	return blocks;
}

static QFont MakeSgFont(const QFont &base, uint32_t bits) {
	QFont f = (bits & kStyleCode)
		? QFontDatabase::systemFont(QFontDatabase::FixedFont)
		: base;
	f.setPixelSize(std::max(10, base.pixelSize() > 0 ? base.pixelSize() : 11));
	if (bits & kStyleBold) f.setBold(true);
	if (bits & kStyleItalic) f.setItalic(true);
	if (bits & kStyleUnderline) f.setUnderline(true);
	if (bits & kStyleStrike) f.setStrikeOut(true);
	return f;
}

static uint32_t StyleBitsAt(const SgRichRun &run, int charIdx, uint32_t baseBits) {
	uint32_t b = baseBits;
	for (const auto &sp : run.spans) {
		if (charIdx >= sp.offset && charIdx < sp.offset + sp.length) {
			b |= sp.bits;
		}
	}
	return b;
}

struct SgStyledWord {
	QString text;
	uint32_t bits = 0;
	bool isSpace = false;
};

static std::vector<SgStyledWord> TokenizeRichRun(const SgRichRun &run, uint32_t baseBits) {
	std::vector<SgStyledWord> out;
	const QString &s = run.text;
	if (s.isEmpty()) return out;

	// Build per-char style mask; if no explicit hashtag entities exist, detect plain hashtags
	// ONLY outside Code/Pre spans and NEVER splitting contractions like "#I'm".
	std::vector<uint32_t> masks(size_t(s.size()), baseBits);
	bool anyCode = false;
	bool anyExplicitHashtag = false;
	for (const auto &sp : run.spans) {
		if (sp.bits & kStyleCode) anyCode = true;
		if (sp.bits & kStyleHashtag) anyExplicitHashtag = true;
		const int a = std::clamp(sp.offset, 0, int(s.size()));
		const int b = std::clamp(sp.offset + sp.length, a, int(s.size()));
		for (int i = a; i < b; ++i) masks[size_t(i)] |= sp.bits;
	}
	if (!anyExplicitHashtag) {
		static const QRegularExpression kSafeHashtagRe(u"(?:^|\\s)(#[\\p{L}\\p{N}_]{2,})(?=$|[\\s,.;:!?()\\[\\]])"_q);
		auto it = kSafeHashtagRe.globalMatch(s);
		while (it.hasNext()) {
			const auto m = it.next();
			const int st = m.capturedStart(1);
			const int en = m.capturedEnd(1);
			bool inCode = false;
			for (int i = st; i < en; ++i) {
				if (masks[size_t(i)] & kStyleCode) { inCode = true; break; }
			}
			if (!inCode) {
				for (int i = st; i < en; ++i) masks[size_t(i)] |= kStyleHashtag;
			}
		}
	}
	(void)anyCode;

	int pos = 0;
	while (pos < s.size()) {
		const bool sp = s[pos].isSpace();
		const uint32_t b = masks[size_t(pos)];
		int end = pos + 1;
		while (end < s.size() && (s[end].isSpace() == sp) && (sp || masks[size_t(end)] == b)) {
			++end;
		}
		out.push_back({ s.mid(pos, end - pos), b, sp });
		pos = end;
	}
	return out;
}

static std::vector<int> ComputeTableColumnWidths(
		const DockContentBlock &tbl,
		int totalW,
		const QFont &fBody) {
	const int cols = std::max(1, tbl.colCount);
	std::vector<int> maxNatural(cols, 34);
	std::vector<int> minRequired(cols, 34);
	for (const auto &r : tbl.rows) {
		for (int c = 0; c < cols; ++c) {
			const auto &cell = r.cells[c];
			const uint32_t baseB = cell.isHeader ? kStyleBold : kStyleNone;
			const auto words = TokenizeRichRun(cell.run, baseB);
			int fullW = 12;
			int longestWord = 30;
			for (const auto &w : words) {
				const QFontMetrics fm(MakeSgFont(fBody, w.bits));
				const int ww = fm.horizontalAdvance(w.isSpace ? u" "_q : w.text);
				fullW += ww;
				if (!w.isSpace) {
					longestWord = std::max(longestWord, ww + 12);
				}
			}
			minRequired[c] = std::max(minRequired[c], std::min(longestWord, int(totalW * 0.42)));
			const int cap = (cols >= 3) ? std::max(minRequired[c], std::min(fullW, int(totalW * 0.56))) : fullW;
			maxNatural[c] = std::max(maxNatural[c], cap);
		}
	}
	// For 3-column tables where col 0 is narrow (e.g. Serial) and col 2 is medium (e.g. #F2026AL__01),
	// keep col 0 & col 2 tight to their natural width so col 1 (Title) gets maximum readable width!
	if (cols == 3 && (maxNatural[0] + maxNatural[2] < int(totalW * 0.55))) {
		const int w0 = std::clamp(maxNatural[0], 36, int(totalW * 0.16));
		const int w2 = std::clamp(maxNatural[2], 78, int(totalW * 0.34));
		const int w1 = std::max(60, totalW - w0 - w2);
		return { w0, w1, w2 };
	}
	int sum = 0;
	for (int w : maxNatural) sum += w;
	std::vector<int> widths(cols, totalW / cols);
	if (sum <= 0) return widths;
	int used = 0;
	for (int c = 0; c < cols; ++c) {
		if (c == cols - 1) {
			widths[c] = std::max(30, totalW - used);
		} else {
			const int w = std::clamp(int((double(maxNatural[c]) / double(sum)) * totalW), 30, std::max(30, totalW - (cols - 1 - c) * 30));
			widths[c] = w;
			used += w;
		}
	}
	return widths;
}

QString ExtractSpecialMessageText(not_null<HistoryItem*> item) {
	// Primary fix (#111): When a message has an Iv::RichPage (e.g., native Telegram Table/Article),
	// use ONLY the canonical Iv::RichPage content — NEVER prepend item->originalText(), because
	// Telegram stores a foreign legacy fallback ("Fall 2026 Anime List Table") in originalText().
	const auto rich = item->fullRichPage() ? item->fullRichPage() : item->richPage();
	if (rich && !rich->blocks.empty()) {
		QStringList plainLines;
		QJsonArray jsonBlocks;
		AppendRichPageBlocks(rich->blocks, plainLines, jsonBlocks);
		const QString plainJoined = plainLines.join(u"\n"_q).trimmed();
		if (!plainJoined.isEmpty()) {
			if (!jsonBlocks.isEmpty()) {
				const QString jsonStr = QString::fromUtf8(
					QJsonDocument(jsonBlocks).toJson(QJsonDocument::Compact));
				return plainJoined + QString::fromLatin1(kSgRichMarker) + jsonStr;
			}
			return plainJoined;
		}
	}

	QString out = item->originalText().text.trimmed();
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
				const QString richMark = QString::fromLatin1(kSgRichMarker);
				const bool betterText = !extracted.isEmpty() && extracted != r.fullText && (
					(extracted.contains(richMark) && !r.fullText.contains(richMark))
					|| extracted.size() > r.fullText.size()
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
				// Always hydrate the live HistoryItem* via requestMessageData so
				// SpecialDockNativeState can attach a 100% 1:1 native HistoryView::Element
				// even when [[SG_RICH_V1]] fallback text is already cached on disk.
				const uint64_t reqKey = (r.chatId << 24) ^ uint64_t(r.messageId);
				if (const auto peer = session.data().peerLoaded(PeerId(r.chatId))) {
					if (_hydrateRequested.insert(reqKey).second) {
						::TeleStream::TeleStreamRuntime::instance().hub().log_module(
							"INFO", "SPECIAL",
							"Requesting live HistoryItem hydration for special pin #" + std::to_string(idx)
							+ " peer=" + std::to_string(r.chatId)
							+ " msgId=" + std::to_string(r.messageId));
						const auto weakDock = base::make_weak(this);
						session.api().requestMessageData(peer, MsgId(r.messageId), [weakDock, idx, fid] {
							if (const auto dock = weakDock.get()) {
								if (const auto loaded = dock->_controller->session().data().message(fid)) {
									const QString extracted = ExtractSpecialMessageText(loaded);
									::TeleStream::TeleStreamRuntime::instance().hub().log_module(
										"INFO", "SPECIAL",
										"Live HistoryItem hydration completed for pin #" + std::to_string(idx)
										+ ": chars=" + std::to_string(extracted.size())
										+ " lines=" + std::to_string(extracted.count(QChar('\n')) + 1));
									if (!extracted.isEmpty()) {
										::TeleStream::TeleStreamRuntime::instance().updateSpecialMessageText(
											idx, extracted.toUtf8().toStdString(),
											loaded->history()->peer->name().toUtf8().toStdString());
									}
									dock->refreshEntries();
									dock->notifyParentRelayout();
								}
							}
						});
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
	fBody.setPixelSize(11);
	const QFontMetrics fmBody(fBody);
	const int lineH = std::max(17, fmBody.height() + 3);
	const int effW = (width() > 80) ? width() : 260;
	const int cardW = std::max(120, effW - 18);
	const int maxTextW = std::max(60, cardW - 20);

	auto countRunLines = [&](const SgRichRun &run, int maxW, uint32_t baseBits) {
		const auto words = TokenizeRichRun(run, baseBits);
		if (words.empty()) return 1;
		int l = 0, cx = 0;
		for (const auto &w : words) {
			const QFontMetrics fm(MakeSgFont(fBody, w.bits));
			if (w.isSpace) {
				const int sw = fm.horizontalAdvance(QChar(' '));
				if (cx > 0 && cx + sw <= maxW) cx += sw;
				continue;
			}
			const int ww = fm.horizontalAdvance(w.text);
			if (cx > 0 && cx + ww > maxW) { ++l; cx = ww; }
			else { cx += ww; }
		}
		return std::max(1, l + 1);
	};

	auto *native = GetNativeState(this);
	if (native) {
		native->syncViews(_rows, std::max(100, cardW - 4));
	}
	int totalY = 6;
	for (int idx = 0; idx < int(_rows.size()); ++idx) {
		const auto &row = _rows[idx];
		if (native && native->hasView(idx)) {
			const int cardH = 22 + std::max(lineH, native->viewHeight(idx)) + 8;
			totalY += cardH + 6;
			continue;
		}
		const auto blocks = ParseSpecialCardBlocks(row.fullText);
		int bodyH = 0;
		for (const auto &blk : blocks) {
			if (blk.isTable) {
				const auto colW = ComputeTableColumnWidths(blk, maxTextW, fBody);
				for (const auto &tr : blk.rows) {
					int maxCellLines = 1;
					for (int ci = 0; ci < blk.colCount; ++ci) {
						const auto &cell = tr.cells[ci];
						const int cw = std::max(20, colW[ci] - 12);
						const uint32_t bb = cell.isHeader ? kStyleBold : kStyleNone;
						maxCellLines = std::max(maxCellLines, countRunLines(cell.run, cw, bb));
					}
					bodyH += maxCellLines * lineH + 10;
				}
				bodyH += 6;
			} else if (blk.run.text.trimmed().isEmpty()) {
				bodyH += lineH / 2;
			} else {
				const uint32_t bb = blk.isTitle ? kStyleBold : kStyleNone;
				bodyH += countRunLines(blk.run, maxTextW, bb) * lineH + (blk.isTitle ? 4 : 0);
			}
		}
		const int cardH = 22 + std::max(lineH, bodyH) + 12;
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
			base::call_delayed(0, this, [weakSelf] {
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

	const QRect listArea(0, kResizerH + kHeaderH, width(), std::max(0, height() - (kResizerH + kHeaderH)));
	const bool overResizer = rectResizer().contains(pt);
	const bool hAdd = rectAddBtn().contains(pt);
	const bool hCol = rectCollapseBtn().contains(pt);
	if (!overResizer && !hAdd && !hCol) {
		bool overCardBtn = false;
		for (const auto &b : _btnHits) {
			if (b.rect.contains(pt)) { overCardBtn = true; break; }
		}
		if (!overCardBtn) {
			if (auto *native = GetNativeState(this)) {
				QCursor natCur = style::cur_default;
				if (native->handleMouseMove(pt, listArea, natCur)) {
					setCursor(natCur);
					_hoverResizer = false;
					_hoverAdd = false;
					_hoverCollapse = false;
					Ui::RpWidget::mouseMoveEvent(e);
					return;
				}
			}
		}
	}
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
	if (auto *native = GetNativeState(this)) {
		const QRect listArea(0, kResizerH + kHeaderH, width(), std::max(0, height() - (kResizerH + kHeaderH)));
		if (native->handleMouseRelease(e->pos(), listArea, e->button())) {
			e->accept();
			return;
		}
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
	if (auto *native = GetNativeState(this)) {
		const QRect listArea(0, kResizerH + kHeaderH, width(), std::max(0, height() - (kResizerH + kHeaderH)));
		if (native->handleDoubleClick(e->pos(), listArea, e->button())) {
			e->accept();
			return;
		}
	}
	Ui::RpWidget::mouseDoubleClickEvent(e);
}

void TsbSpecialMessagesDock::leaveEventHook(QEvent *e) {
	if (auto *native = GetNativeState(this)) {
		native->handleLeave();
	}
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
		// 4b. Native 1:1 HistoryView::Element click / drag-selection (monospace copy, #tag per-chat search, links, text selection)
		if (auto *native = GetNativeState(this)) {
			const QRect listArea(0, kResizerH + kHeaderH, width(), std::max(0, height() - (kResizerH + kHeaderH)));
			if (native->handleMousePress(pt, listArea, e->button())) {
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
	if (!listArea.isEmpty()
		&& ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().special_pane_chat_bg
		&& _controller) {
		if (const auto theme = _controller->defaultChatTheme()) {
			const auto &bg = theme->background();
			p.save();
			p.setClipRect(listArea);
			if (bg.tile && !bg.preparedForTiled.isNull()) {
				p.drawTiledPixmap(listArea, QPixmap::fromImage(bg.preparedForTiled));
			} else if (!bg.prepared.isNull()) {
				const auto rects = Ui::ComputeChatBackgroundRects(listArea.size(), bg.prepared.size());
				p.drawImage(rects.to.translated(listArea.topLeft()), bg.prepared, rects.from);
			} else if (bg.colorForFill) {
				p.fillRect(listArea, *bg.colorForFill);
			}
			p.restore();
		}
	}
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
	const int cardX = 8;
	const int cardW = std::max(120, width() - 18);
	const int textPadX = 10;
	const int maxTextW = std::max(60, cardW - textPadX * 2);

	static const QRegularExpression kHashtagRe(u"(#[\\p{L}\\p{N}_]+)"_q);

	int y = listArea.top() + 6 - _scrollOffset;

	struct TokenDraw {
		QString text;
		uint32_t bits = 0;
		int x = 0;
		int lineIdx = 0;
		int w = 0;
	};
	struct LineMeta {
		int width = 0;
	};

	const int cellPadX = 6;
	const int cellPadY = 5;
	const int rowLineH = std::max(17, fmBody.height() + 3);

	auto layoutRichRun = [&](const SgRichRun &run, int maxW, uint32_t baseBits, std::vector<TokenDraw> &outTokens, std::vector<LineMeta> &outLines) -> int {
		const auto words = TokenizeRichRun(run, baseBits);
		int curLine = 0, curX = 0;
		outLines.clear();
		outLines.push_back({ 0 });
		for (const auto &w : words) {
			const QFontMetrics fm(MakeSgFont(fBody, w.bits));
			if (w.isSpace) {
				const int sw = fm.horizontalAdvance(QChar(' '));
				if (curX > 0 && curX + sw <= maxW) {
					curX += sw;
				}
				continue;
			}
			const int ww = fm.horizontalAdvance(w.text);
			if (curX > 0 && curX + ww > maxW) {
				++curLine;
				curX = 0;
				outLines.push_back({ 0 });
			}
			outTokens.push_back({ w.text, w.bits, curX, curLine, ww });
			curX += ww;
			outLines[size_t(curLine)].width = curX;
		}
		return std::max(1, int(outLines.size()));
	};

	auto drawAlignedTokens = [&](
			const std::vector<TokenDraw> &tokens,
			const std::vector<LineMeta> &lines,
			int boxX,
			int boxY,
			int boxW,
			int boxH,
			int align,
			bool vCenter,
			uint64 chatId) {
		const int totalTextH = int(lines.size()) * rowLineH;
		const int startY = vCenter ? (boxY + std::max(0, (boxH - totalTextH) / 2)) : boxY;
		for (const auto &tk : tokens) {
			const int lw = (tk.lineIdx < int(lines.size())) ? lines[size_t(tk.lineIdx)].width : 0;
			int dx = 0;
			if (align == 1) dx = std::max(0, (boxW - lw) / 2);
			else if (align == 2) dx = std::max(0, boxW - lw);
			const QRect tr(boxX + dx + tk.x, startY + tk.lineIdx * rowLineH, tk.w, rowLineH);
			const bool isTag = (tk.bits & kStyleHashtag) != 0;
			const bool isLink = (tk.bits & kStyleLink) != 0;
			const bool tHov = isTag && tr.contains(_hoverPos);
			if (tHov) {
				QPainterPath tp;
				tp.addRoundedRect(QRectF(tr.adjusted(-2, 1, 2, -1)), 3.0, 3.0);
				p.fillPath(tp, WithAlpha(accent, 45));
			}
			QFont f = MakeSgFont(fBody, tk.bits);
			if (tHov) f.setUnderline(true);
			p.setFont(f);
			p.setPen((isTag || isLink) ? accentTxt : fgMain);
			p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter, tk.text);
			if (isTag && listArea.intersects(tr)) {
				_tagHits.push_back({ tr.adjusted(-2, 0, 2, 0).intersected(listArea), tk.text, chatId });
			}
		}
	};

	const QColor gridBorderCol = WithAlpha(fgSub, 78);
	const QColor gridInnerCol  = WithAlpha(fgSub, 52);
	const QColor tblBgBase     = WithAlpha(bgHead, 155);
	const QColor tblHdrBg      = WithAlpha(bgMain, 130);
	const QColor tblStripeBg   = WithAlpha(bgMain, 60);

	auto *native = GetNativeState(this);
	if (native) {
		native->syncViews(_rows, std::max(100, cardW - 4));
	}
	for (int i = 0; i < int(_rows.size()); ++i) {
		const auto &row = _rows[i];
		if (native && native->hasView(i)) {
			const int cardHeaderH = 22;
			const int viewW = std::max(100, cardW - 4);
			const int viewH = std::max(rowLineH, native->viewHeight(i));
			const int cardH = cardHeaderH + viewH + 8;
			const QRect cardR(cardX, y, cardW, cardH);

			if (cardR.bottom() >= listArea.top() && cardR.top() <= listArea.bottom()) {
				QPainterPath cp;
				cp.addRoundedRect(QRectF(cardR), 6.0, 6.0);
				p.fillPath(cp, bgCard);
				p.setPen(QPen(borderCol, 1.0));
				p.drawPath(cp);

				QPainterPath ap;
				ap.addRoundedRect(QRectF(cardR.left() + 1, cardR.top() + 4, 3.0, cardR.height() - 8), 1.5, 1.5);
				p.fillPath(ap, accent);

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

				// Paint the ACTUAL 1:1 native HistoryView::Element right inside the card!
				const QRect viewRect(cardR.left() + 2, cardR.top() + cardHeaderH, viewW, viewH);
				native->paintRow(p, i, viewRect, listArea);
			} else if (auto *rv = native->rowAt(i)) {
				rv->viewRect = QRect();
			}
			y += cardH + 6;
			continue;
		}
		const auto blocks = ParseSpecialCardBlocks(row.fullText);

		struct LaidOutCell {
			std::vector<TokenDraw> tokens;
			std::vector<LineMeta> lines;
			int align = 0;
			bool isHeader = false;
		};
		struct LaidOutBlock {
			bool isTable = false;
			bool isTitle = false;
			bool bordered = true;
			bool striped = true;
			int align = 0;
			int height = 0;
			std::vector<TokenDraw> paraTokens;
			std::vector<LineMeta> paraLines;
			std::vector<int> colWidths;
			std::vector<int> rowHeights;
			std::vector<bool> rowIsHeader;
			std::vector<std::vector<LaidOutCell>> cells;
		};
		std::vector<LaidOutBlock> laidOut;
		int totalBodyH = 0;
		for (const auto &blk : blocks) {
			LaidOutBlock lb;
			lb.isTable = blk.isTable;
			lb.isTitle = blk.isTitle;
			lb.bordered = blk.bordered;
			lb.striped = blk.striped;
			lb.align = blk.align;
			if (blk.isTable) {
				lb.colWidths = ComputeTableColumnWidths(blk, maxTextW, fBody);
				lb.rowHeights.reserve(blk.rows.size());
				lb.rowIsHeader.reserve(blk.rows.size());
				lb.cells.resize(blk.rows.size());
				int tblH = 0;
				for (size_t ri = 0; ri < blk.rows.size(); ++ri) {
					const auto &tr = blk.rows[ri];
					lb.rowIsHeader.push_back(tr.isHeader);
					lb.cells[ri].resize(size_t(blk.colCount));
					int maxLines = 1;
					for (int ci = 0; ci < blk.colCount; ++ci) {
						const auto &cell = tr.cells[ci];
						const int cw = std::max(20, lb.colWidths[ci] - cellPadX * 2);
						const uint32_t bb = cell.isHeader ? kStyleBold : kStyleNone;
						auto &lc = lb.cells[ri][ci];
						lc.align = cell.align;
						lc.isHeader = cell.isHeader;
						const int nl = layoutRichRun(cell.run, cw, bb, lc.tokens, lc.lines);
						maxLines = std::max(maxLines, nl);
					}
					const int rh = maxLines * rowLineH + cellPadY * 2;
					lb.rowHeights.push_back(rh);
					tblH += rh;
				}
				lb.height = tblH + 6;
			} else if (blk.run.text.trimmed().isEmpty()) {
				lb.height = rowLineH / 2;
			} else {
				const uint32_t bb = blk.isTitle ? kStyleBold : kStyleNone;
				const int nl = layoutRichRun(blk.run, maxTextW, bb, lb.paraTokens, lb.paraLines);
				lb.height = nl * rowLineH + (blk.isTitle ? 4 : 0);
			}
			totalBodyH += lb.height;
			laidOut.push_back(std::move(lb));
		}

		const int cardHeaderH = 22;
		const int cardH = cardHeaderH + std::max(rowLineH, totalBodyH) + 12;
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

			// Card body: 1:1 RichPage paragraphs, centered titles & native bordered tables
			int curBodyY = cardR.top() + cardHeaderH + 2;
			const int originX = cardR.left() + textPadX;
			for (const auto &lb : laidOut) {
				if (!lb.isTable) {
					if (!lb.paraTokens.empty()) {
						drawAlignedTokens(
							lb.paraTokens, lb.paraLines,
							originX, curBodyY, maxTextW, lb.height,
							lb.align, lb.isTitle, row.chatId);
					}
					curBodyY += lb.height;
					continue;
				}
				const int tblY = curBodyY + 3;
				const int tblH = lb.height - 6;
				const QRect tblRect(originX, tblY, maxTextW, tblH);
				QPainterPath tpBorder;
				tpBorder.addRoundedRect(QRectF(tblRect), 6.0, 6.0);
				p.save();
				p.setClipPath(tpBorder, Qt::IntersectClip);
				p.fillPath(tpBorder, tblBgBase);

				int ry = tblY;
				for (size_t ri = 0; ri < lb.rowHeights.size(); ++ri) {
					const int rh = lb.rowHeights[ri];
					const bool isHdr = lb.rowIsHeader[ri];
					if (isHdr) {
						p.fillRect(QRect(originX, ry, maxTextW, rh), tblHdrBg);
					} else if (lb.striped && (ri % 2 == 1)) {
						p.fillRect(QRect(originX, ry, maxTextW, rh), tblStripeBg);
					}
					int cx = originX;
					for (size_t ci = 0; ci < lb.colWidths.size(); ++ci) {
						const int cw = lb.colWidths[ci];
						const auto &lc = lb.cells[ri][ci];
						drawAlignedTokens(
							lc.tokens, lc.lines,
							cx + cellPadX, ry + cellPadY,
							std::max(10, cw - cellPadX * 2),
							std::max(rowLineH, rh - cellPadY * 2),
							lc.align, true, row.chatId);
						if (lb.bordered && (ci + 1 < lb.colWidths.size())) {
							p.setPen(QPen(gridInnerCol, 1.0));
							p.drawLine(cx + cw, ry, cx + cw, ry + rh);
						}
						cx += cw;
					}
					if (lb.bordered && (ri + 1 < lb.rowHeights.size())) {
						p.setPen(QPen(isHdr ? gridBorderCol : gridInnerCol, 1.0));
						p.drawLine(originX, ry + rh, originX + maxTextW, ry + rh);
					}
					ry += rh;
				}
				p.restore();
				if (lb.bordered) {
					p.setPen(QPen(gridBorderCol, 1.0));
					p.drawPath(tpBorder);
				}
				curBodyY += lb.height;
			}
		}

		y += cardH + 6;
	}

	const int prevContentH = _contentHeight;
	_contentHeight = (y + _scrollOffset) - listArea.top() + 6;
	if (_contentHeight != prevContentH && !_resizing && _customHeight == 0) {
		const auto weakSelf = base::make_weak(this);
		base::call_delayed(0, this, [weakSelf] {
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

// ============================================================================
// SgFloatingPlayerButton — Floating Player Launcher Above Proxy Icon (v5.7.12)
// 100% Native Telegram Division A (Ui::AbstractButton + PainterHighQualityEnabler
// + style::palette) & Division B (rpl::lifetime reactive playlist count).
// ============================================================================
SgFloatingPlayerButton::SgFloatingPlayerButton(QWidget *parent)
: Ui::AbstractButton(parent)
, _playlistCount(InternalPlayerPlaylistCount()) {
	// v5.7.13 (#185): Match Telegram ConnectingWidget Proxy button exact 1:1 diameter & footprint.
	const int outerSize = std::max(32, st::connectingLeft.height());
	resize(outerSize, outerSize);
	setCursor(style::cur_pointer);
	setClickedCallback([] {
		::TeleStream::TeleStreamRuntime::instance().hub().log_module(
			"INFO", "PLAYER_LAUNCHER",
			"Floating player button clicked (playlist_count=" + std::to_string(InternalPlayerPlaylistCount()) + ")");
		OpenOrFocusInternalPlayer();
	});
	InternalPlayerPlaylistCountValue(
	) | rpl::on_next([=](int count) {
		if (_playlistCount != count) {
			_playlistCount = count;
			update();
		}
	}, lifetime());
	style::PaletteChanged(
	) | rpl::on_next([=] {
		update();
	}, lifetime());
}

void SgFloatingPlayerButton::paintEvent(QPaintEvent *) {
	QPainter p(this);
	PainterHighQualityEnabler hq(p);

	const bool hasItems = (_playlistCount > 0);
	const bool over = isOver();
	const bool down = isDown();
	const int mTop = st::connectingMargin.top();
	const int mBot = st::connectingMargin.bottom();
	const double circleDiam = std::max(24.0, double(width() - mTop - mBot - 4));
	const QRectF circle((width() - circleDiam) * 0.5, (height() - circleDiam) * 0.5, circleDiam, circleDiam);

	// Subtle elevation shadow matching Telegram floating Proxy pill exact 1:1
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0, 0, 0, 64));
	p.drawEllipse(circle.translated(0.0, 1.0));

	QColor fillColor;
	QColor borderColor;
	QColor iconColor;
	if (hasItems) {
		fillColor = down ? st::activeButtonBg->c.darker(115)
			: (over ? st::activeButtonBgOver->c : st::activeButtonBg->c);
		borderColor = WithAlpha(Qt::white, over ? 110 : 60);
		iconColor = st::activeButtonFg->c;
	} else {
		// Monochrome / disabled-like appearance when playlist is empty — still 100% clickable!
		fillColor = down ? st::windowBgRipple->c
			: (over ? st::windowBgOver->c.lighter(112) : st::windowBgOver->c);
		borderColor = WithAlpha(st::windowSubTextFg->c, over ? 140 : 85);
		iconColor = WithAlpha(st::windowSubTextFg->c, over ? 235 : 175);
	}
	p.setPen(QPen(borderColor, 1.2));
	p.setBrush(fillColor);
	p.drawEllipse(circle);

	// Crisp centered Play triangle icon scaled proportionally to exact 1:1 Proxy circle
	const double triR = circleDiam * 0.21;
	const double cx = circle.center().x() + triR * 0.16;
	const double cy = circle.center().y();
	QPainterPath tri;
	tri.moveTo(cx - triR * 0.80, cy - triR);
	tri.lineTo(cx + triR * 1.05, cy);
	tri.lineTo(cx - triR * 0.80, cy + triR);
	tri.closeSubpath();
	p.setPen(Qt::NoPen);
	p.setBrush(iconColor);
	p.drawPath(tri);

	// Compact numeric playlist-count badge tucked at top-right rim (hidden when empty)
	if (hasItems) {
		const QString badgeTxt = (_playlistCount > 99) ? u"99+"_q : QString::number(_playlistCount);
		QFont bf = st::semiboldFont;
		bf.setPixelSize(badgeTxt.size() >= 3 ? 8 : 9);
		bf.setWeight(QFont::Bold);
		p.setFont(bf);
		const int bh = 14;
		const int bw = std::max(14, QFontMetrics(bf).horizontalAdvance(badgeTxt) + 7);
		const QRectF badgeRect(width() - bw - 0.5, 0.5, double(bw), double(bh));
		p.setPen(QPen(st::windowBg->c, 1.3));
		p.setBrush(st::dialogsUnreadBg->c);
		p.drawRoundedRect(badgeRect, 7.0, 7.0);
		p.setPen(st::dialogsUnreadFg->c);
		p.drawText(badgeRect, Qt::AlignCenter, badgeTxt);
	}
}

} // namespace Settings
