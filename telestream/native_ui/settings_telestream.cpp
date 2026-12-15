/*
TeleStream Engine — Native Telegram Desktop Settings Section & Modal Layer.
100% native Telegram Desktop GUI management protocol (Settings::Section,
Ui::VerticalLayout, Ui::GenericBox, SingleChoiceBox, native st::* themes/icons).
Zero HTML/JS/CSS/WebView and zero separate floating QWidget windows.
*/
#include "settings/sections/settings_telestream.h"

#include "core/application.h"
#include "settings/sections/settings_main.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/single_choice_box.h"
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

#include "telestream/tsb_runtime.hpp"

#include <QtCore/QEvent>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeyEvent>
#include <QtWidgets/QFileDialog>

#include <algorithm>
#include <string>
#include <vector>

namespace Settings {
namespace {

[[nodiscard]] QString ToQ(const std::string &s) {
	return QString::fromUtf8(s.data(), int(s.size()));
}

void SaveRuntimeWithToast(
		not_null<Window::Controller*> window,
		const tsb::RuntimeSettings &next,
		const QString &okMessage) {
	tsb::RuntimeSettings saved{};
	std::string err;
	if (::TeleStream::TeleStreamRuntime::instance().config().save_runtime(next, saved, err)) {
		window->showToast(okMessage);
	} else {
		window->showToast(u"TeleStream save failed: "_q + ToQ(err));
	}
}

void ShowUploadQueueBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(rpl::single(u"TeleStream Batch-of-8 Upload Queue"_q));
	box->setWidth(st::boxWideWidth);
	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });

	const auto container = box->verticalLayout();
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	const auto items = rt.snapshotUploadQueue();

	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Queued & Active Items (%1)"_q.arg(int(items.size()))));

	if (items.empty()) {
		container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				u"No files queued in TeleStream Batch-of-8 orchestrator yet.\n"
				"Use 'Queue Local Files into TeleStream Batch' or drag files directly into any Telegram chat "
				"(MTProto Storage::Uploader automatically uses your active Batch-of-8 32 MiB Fair-Share settings)."_q,
				st::boxLabel),
			st::boxRowPadding);
	} else {
		for (const auto &it : items) {
			const auto thumbTag = it.has_video_thumb ? u" [Video Thumb]"_q : QString();
			const auto label = u"#%1  %2 (%3)%4"_q
				.arg(it.id)
				.arg(ToQ(it.file_name))
				.arg(ToQ(tsb::ConsoleHub::format_bytes(it.size_bytes)))
				.arg(thumbTag);
			AddButtonWithLabel(
				container,
				rpl::single(label),
				rpl::single(ToQ(it.status)),
				st::settingsButtonNoIcon);
		}
	}
	Ui::AddSkip(container);
}

void ShowConsoleHubBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::Controller*> window) {
	box->setTitle(rpl::single(u"TeleStream Live Console & Trace Hub"_q));
	box->setWidth(st::boxWideWidth);

	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	const auto lines = rt.recentLogLines(80);
	QString joined;
	for (const auto &l : lines) {
		joined += ToQ(l);
		joined += QLatin1Char('\n');
	}
	if (joined.isEmpty()) {
		joined = u"(No console events recorded yet.)"_q;
	}

	box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Copy Logs"_q), [=] {
		QGuiApplication::clipboard()->setText(joined);
		window->showToast(u"Copied TeleStream console trace to clipboard"_q);
	});

	const auto container = box->verticalLayout();
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(
		container,
		rpl::single(u"Engine Uptime: %1  |  Loopback Requests: %2"_q
			.arg(ToQ(rt.hub().uptime_str()))
			.arg(rt.hub().total_requests())));
	container->add(
		object_ptr<Ui::FlatLabel>(
			container,
			joined,
			st::boxLabel),
		st::boxRowPadding);
	Ui::AddSkip(container);
}

class TeleStream final : public Section<TeleStream> {
public:
	TeleStream(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

TeleStream::TeleStream(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> TeleStream::title() {
	return rpl::single(u"TeleStream Engine"_q);
}

void TeleStream::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	FillTeleStreamContent(content, &controller()->window());
	Ui::ResizeFitChild(this, content);
}

class TeleStreamShortcutFilter final : public QObject {
public:
	explicit TeleStreamShortcutFilter(QObject *parent) : QObject(parent) {}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (event && event->type() == QEvent::KeyPress) {
			const auto ke = static_cast<QKeyEvent*>(event);
			const auto mods = ke->modifiers();
			if ((mods & Qt::ControlModifier)
				&& (mods & Qt::ShiftModifier)
				&& ke->key() == Qt::Key_T) {
				if (const auto window = Core::App().activeWindow()) {
					if (const auto session = window->sessionController()) {
						session->showSettings(TeleStreamId());
					} else {
						ShowTeleStreamBox(window);
					}
					return true;
				}
			}
		}
		return QObject::eventFilter(watched, event);
	}
};

TeleStreamShortcutFilter *g_shortcutFilter = nullptr;

} // namespace

Type TeleStreamId() {
	return TeleStream::Id();
}

void FillTeleStreamContent(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::Controller*> window) {
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	auto rs = rt.config().get_runtime();

	// =========================================================================
	// 1. Vessel & Zero-Trust Security Posture
	// =========================================================================
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, rpl::single(u"TeleStream Engine & Zero-Trust Security"_q));

	AddButtonWithLabel(
		container,
		rpl::single(u"Engine & Vessel"_q),
		rpl::single(u"v%1 (Telegram %2)"_q
			.arg(ToQ(std::string(::TeleStream::kVersionString)))
			.arg(ToQ(std::string(::TeleStream::kUpstreamTag)))),
		st::settingsButton,
		{ &st::menuIconPowerUsage }
	)->setClickedCallback([=] {
		window->showToast(u"Native C++23 TeleStream Engine baked directly into Telegram Desktop"_q);
	});

	AddButtonWithLabel(
		container,
		rpl::single(u"Security Posture"_q),
		rpl::single(u"CFG + CET + 127.0.0.1 Only"_q),
		st::settingsButton,
		{ &st::menuIconLock }
	)->setClickedCallback([=] {
		window->showToast(u"Zero-Trust: 127.0.0.1 loopback bind, DNS-rebinding guard, 256-bit CSPRNG token"_q);
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"Copy 256-bit CSPRNG Session Token"_q),
		st::settingsButton,
		{ &st::menuIconCopy }
	)->setClickedCallback([=] {
		const auto tok = ToQ(::TeleStream::TeleStreamRuntime::instance().sessionToken());
		QGuiApplication::clipboard()->setText(tok);
		window->showToast(u"Copied 256-bit Zero-Trust session token to clipboard"_q);
	});

	AddButtonWithLabel(
		container,
		rpl::single(u"Live Console & Trace Hub"_q),
		rpl::single(u"Uptime %1"_q.arg(ToQ(rt.hub().uptime_str()))),
		st::settingsButton,
		{ &st::menuIconStats }
	)->setClickedCallback([=] {
		window->show(Box(ShowConsoleHubBox, window));
	});

	Ui::AddSkip(container);
	Ui::AddDividerText(
		container,
		rpl::single(u"100% native Telegram GUI protocol — zero HTML, JS, CSS, or WebView2. Press Ctrl+Shift+T anywhere to open TeleStream Engine."_q));

	// =========================================================================
	// 2. Batch-of-8 Fair-Share Upload Engine (Wired to MTProto Storage::Uploader)
	// =========================================================================
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, rpl::single(u"Batch-of-8 Fair-Share Upload Engine"_q));

	const auto slotsLabel = container->lifetime().make_state<rpl::variable<QString>>(
		u"%1 slots"_q.arg(rt.maxConcurrentUploads()));
	AddButtonWithLabel(
		container,
		rpl::single(u"Concurrent Upload Slots (MTProto)"_q),
		slotsLabel->value(),
		st::settingsButton,
		{ &st::menuIconSend }
	)->setClickedCallback([=] {
		const std::vector<QString> options = {
			u"1 slot (Sequential)"_q,
			u"2 slots"_q,
			u"3 slots"_q,
			u"4 slots (Balanced)"_q,
			u"5 slots"_q,
			u"6 slots"_q,
			u"7 slots"_q,
			u"8 slots (Full Batch-of-8)"_q,
		};
		const int currentIdx = std::clamp(
			::TeleStream::TeleStreamRuntime::instance().maxConcurrentUploads() - 1,
			0,
			7);
		window->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = rpl::single(u"Concurrent Upload Slots (Batch-of-N)"_q),
				.options = options,
				.initialSelection = currentIdx,
				.callback = [=](int idx) {
					auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
					next.max_concurrent_uploads = std::clamp(idx + 1, 1, 8);
					*slotsLabel = u"%1 slots"_q.arg(next.max_concurrent_uploads);
					SaveRuntimeWithToast(
						window,
						next,
						u"MTProto Uploader set to %1 concurrent slots"_q.arg(next.max_concurrent_uploads));
				},
			});
		}));
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"32 MiB Fair-Share MTProto Pipeline (4 MiB x 8)"_q),
		st::settingsButton,
		{ &st::menuIconManage }
	)->toggleOn(rpl::single(rt.isFairShare32MiBEnabled())
	)->toggledChanges(
	) | rpl::on_next([=](bool enabled) {
		::TeleStream::TeleStreamRuntime::instance().setFairShare32MiBEnabled(enabled);
		window->showToast(enabled
			? u"32 MiB Fair-Share MTProto Upload Pipeline ENABLED"_q
			: u"Reverted to stock 1 MiB/session MTProto upload budget"_q);
	}, container->lifetime());

	AddButtonWithIcon(
		container,
		rpl::single(u"Cross-Group Pipelining (FIFO Album Pre-Upload)"_q),
		st::settingsButton,
		{ &st::menuIconForward }
	)->toggleOn(rpl::single(rs.upload_cross_group_pipeline)
	)->toggledChanges(
	) | rpl::on_next([=](bool enabled) {
		auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		next.upload_cross_group_pipeline = enabled;
		SaveRuntimeWithToast(
			window,
			next,
			enabled ? u"Cross-Group Pipelining enabled"_q : u"Cross-Group Pipelining disabled"_q);
	}, container->lifetime());

	AddButtonWithIcon(
		container,
		rpl::single(u"Staggered Hybrid 4+4 Wave Mode"_q),
		st::settingsButton,
		{ &st::menuIconExperimental }
	)->toggleOn(rpl::single(rs.upload_staggered_hybrid)
	)->toggledChanges(
	) | rpl::on_next([=](bool enabled) {
		auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		next.upload_staggered_hybrid = enabled;
		SaveRuntimeWithToast(
			window,
			next,
			enabled ? u"Staggered Hybrid 4+4 mode enabled"_q : u"Staggered Hybrid 4+4 mode disabled"_q);
	}, container->lifetime());

	const auto retryLabel = container->lifetime().make_state<rpl::variable<QString>>(
		u"%1s"_q.arg(rs.upload_retry_interval_sec));
	AddButtonWithLabel(
		container,
		rpl::single(u"Auto-Retry Backoff Interval"_q),
		retryLabel->value(),
		st::settingsButton,
		{ &st::menuIconRestore }
	)->setClickedCallback([=] {
		const std::vector<int> vals = { 5, 15, 30, 60 };
		const std::vector<QString> opts = {
			u"5 seconds"_q, u"15 seconds (Default)"_q, u"30 seconds"_q, u"60 seconds"_q
		};
		const auto cur = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().upload_retry_interval_sec;
		int initIdx = 1;
		for (int i = 0; i < int(vals.size()); ++i) {
			if (vals[i] == cur) initIdx = i;
		}
		window->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = rpl::single(u"Upload Auto-Retry Interval"_q),
				.options = opts,
				.initialSelection = initIdx,
				.callback = [=](int idx) {
					auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
					next.upload_retry_interval_sec = vals[std::clamp(idx, 0, int(vals.size()) - 1)];
					*retryLabel = u"%1s"_q.arg(next.upload_retry_interval_sec);
					SaveRuntimeWithToast(
						window,
						next,
						u"Upload retry interval set to %1s"_q.arg(next.upload_retry_interval_sec));
				},
			});
		}));
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"Queue Local Files into TeleStream Batch"_q),
		st::settingsButton,
		{ &st::menuIconAdd }
	)->setClickedCallback([=] {
		const auto files = QFileDialog::getOpenFileNames(
			nullptr,
			u"Select Files for TeleStream Batch-of-8 Queue"_q);
		if (files.isEmpty()) return;
		for (const auto &f : files) {
			::TeleStream::TeleStreamRuntime::instance().enqueueUploadFile(f.toUtf8().toStdString());
		}
		window->showToast(u"Queued %1 file(s) into TeleStream Batch-of-8 orchestrator"_q.arg(files.size()));
	});

	AddButtonWithLabel(
		container,
		rpl::single(u"View Batch-of-8 Upload Queue"_q),
		rpl::single(u"%1 items"_q.arg(int(rt.snapshotUploadQueue().size()))),
		st::settingsButton,
		{ &st::menuIconStorage }
	)->setClickedCallback([=] {
		window->show(Box(ShowUploadQueueBox));
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"Sweep Upload Staging Cache"_q),
		st::settingsButton,
		{ &st::menuIconDelete }
	)->setClickedCallback([=] {
		const auto removed = ::TeleStream::TeleStreamRuntime::instance().sweepStagingCache();
		window->showToast(u"Swept %1 orphaned staging cache entry(s)"_q.arg(int(removed)));
	});

	Ui::AddSkip(container);
	Ui::AddDivider(container);

	// =========================================================================
	// 3. Loopback-Only Zero-Trust Media Streaming Server (127.0.0.1)
	// =========================================================================
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, rpl::single(u"Zero-Trust Loopback Media Streaming (127.0.0.1)"_q));

	const auto srvLabel = container->lifetime().make_state<rpl::variable<QString>>(
		rt.isLoopbackServerRunning()
			? u"127.0.0.1:%1"_q.arg(rt.loopbackPort())
			: u"Stopped"_q);

	AddButtonWithIcon(
		container,
		rpl::single(u"Loopback Range-Streaming Server (VLC/mpv)"_q),
		st::settingsButton,
		{ &st::menuIconLink }
	)->toggleOn(rpl::single(rt.isLoopbackServerRunning())
	)->toggledChanges(
	) | rpl::on_next([=](bool enabled) {
		auto &runtime = ::TeleStream::TeleStreamRuntime::instance();
		if (enabled) {
			runtime.startLoopbackServer();
		} else {
			runtime.stopLoopbackServer();
		}
		*srvLabel = runtime.isLoopbackServerRunning()
			? u"127.0.0.1:%1"_q.arg(runtime.loopbackPort())
			: u"Stopped"_q;
		auto next = runtime.config().get_runtime();
		next.local_server_enabled = enabled;
		SaveRuntimeWithToast(
			window,
			next,
			enabled
				? u"Loopback Streaming Server active on 127.0.0.1:%1"_q.arg(runtime.loopbackPort())
				: u"Loopback Streaming Server stopped (0 open ports)"_q);
	}, container->lifetime());

	AddButtonWithLabel(
		container,
		rpl::single(u"Active Loopback Endpoint (Copy Health URL)"_q),
		srvLabel->value(),
		st::settingsButton,
		{ &st::menuIconCopy }
	)->setClickedCallback([=] {
		auto &runtime = ::TeleStream::TeleStreamRuntime::instance();
		if (!runtime.isLoopbackServerRunning()) {
			window->showToast(u"Loopback Streaming Server is currently stopped"_q);
			return;
		}
		const auto url = u"http://127.0.0.1:%1/api/health"_q.arg(runtime.loopbackPort());
		QGuiApplication::clipboard()->setText(url);
		window->showToast(u"Copied "_q + url);
	});

	const auto ttlLabel = container->lifetime().make_state<rpl::variable<QString>>(
		u"%1s"_q.arg(rs.stream_max_cache_seconds));
	AddButtonWithLabel(
		container,
		rpl::single(u"Stream Cache Sliding-Window TTL"_q),
		ttlLabel->value(),
		st::settingsButton,
		{ &st::menuIconReschedule }
	)->setClickedCallback([=] {
		const std::vector<int> vals = { 30, 60, 300, 900, 3600 };
		const std::vector<QString> opts = {
			u"30 seconds"_q, u"60 seconds (Default)"_q, u"5 minutes (300s)"_q, u"15 minutes (900s)"_q, u"1 hour (3600s)"_q
		};
		const auto cur = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().stream_max_cache_seconds;
		int initIdx = 1;
		for (int i = 0; i < int(vals.size()); ++i) {
			if (vals[i] == cur) initIdx = i;
		}
		window->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = rpl::single(u"Stream Cache Sliding-Window TTL"_q),
				.options = opts,
				.initialSelection = initIdx,
				.callback = [=](int idx) {
					auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
					next.stream_max_cache_seconds = vals[std::clamp(idx, 0, int(vals.size()) - 1)];
					*ttlLabel = u"%1s"_q.arg(next.stream_max_cache_seconds);
					SaveRuntimeWithToast(
						window,
						next,
						u"Stream cache TTL set to %1s"_q.arg(next.stream_max_cache_seconds));
				},
			});
		}));
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"Evict Expired Stream Caches Now"_q),
		st::settingsButton,
		{ &st::menuIconDelete }
	)->setClickedCallback([=] {
		const auto removed = ::TeleStream::TeleStreamRuntime::instance().evictExpiredStreamCaches();
		window->showToast(u"Evicted %1 expired stream cache file(s)"_q.arg(int(removed)));
	});

	Ui::AddSkip(container);
	Ui::AddDividerText(
		container,
		rpl::single(u"Right-click any video, audio, or document in any Telegram chat and select 'Stream via TeleStream Loopback' to generate an authenticated RFC 7233 Range URL for VLC or mpv."_q));

	// =========================================================================
	// 4. Split-NIC Adapter Routing & Smart MTU Guard
	// =========================================================================
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, rpl::single(u"Split-NIC Adapter Routing & Smart MTU Guard"_q));

	const auto upNicLabel = container->lifetime().make_state<rpl::variable<QString>>(
		ToQ(rs.net_iface_upload.empty() ? "auto" : rs.net_iface_upload));
	const auto dlNicLabel = container->lifetime().make_state<rpl::variable<QString>>(
		ToQ(rs.net_iface_download.empty() ? "auto" : rs.net_iface_download));

	auto openNicPicker = [=](bool isUpload) {
		const auto ifaces = tsb::scan_network_interfaces();
		std::vector<QString> opts;
		std::vector<std::string> ids;
		opts.push_back(u"System Default (auto)"_q);
		ids.push_back("auto");
		const auto curVal = isUpload
			? ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().net_iface_upload
			: ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().net_iface_download;
		int initIdx = 0;
		for (const auto &nic : ifaces) {
			if (nic.is_loopback) continue;
			const auto label = u"%1 (%2%3)"_q
				.arg(ToQ(nic.name))
				.arg(ToQ(nic.ipv4.empty() ? "no IPv4" : nic.ipv4))
				.arg(nic.is_up ? u", UP"_q : u", DOWN"_q);
			if (nic.name == curVal || nic.id == curVal) {
				initIdx = int(opts.size());
			}
			opts.push_back(label);
			ids.push_back(nic.name);
		}
		window->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = rpl::single(isUpload
					? u"Upload Network Adapter (Split-NIC)"_q
					: u"Download Network Adapter (Split-NIC)"_q),
				.options = opts,
				.initialSelection = initIdx,
				.callback = [=](int idx) {
					const auto chosen = ids[std::clamp(idx, 0, int(ids.size()) - 1)];
					auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
					if (isUpload) {
						next.net_iface_upload = chosen;
						*upNicLabel = ToQ(chosen);
					} else {
						next.net_iface_download = chosen;
						*dlNicLabel = ToQ(chosen);
					}
					SaveRuntimeWithToast(
						window,
						next,
						(isUpload ? u"Upload NIC: "_q : u"Download NIC: "_q) + ToQ(chosen));
					::TeleStream::TeleStreamRuntime::instance().applyNetworkRouting();
				},
			});
		}));
	};

	AddButtonWithLabel(
		container,
		rpl::single(u"Upload Network Adapter"_q),
		upNicLabel->value(),
		st::settingsButton,
		{ &st::menuIconNetwork }
	)->setClickedCallback([=] { openNicPicker(true); });

	AddButtonWithLabel(
		container,
		rpl::single(u"Download Network Adapter"_q),
		dlNicLabel->value(),
		st::settingsButton,
		{ &st::menuIconDownload }
	)->setClickedCallback([=] { openNicPicker(false); });

	AddButtonWithIcon(
		container,
		rpl::single(u"Smart MTU Guard (Auto-Fix Download NIC)"_q),
		st::settingsButton,
		{ &st::menuIconSettings }
	)->toggleOn(rpl::single(rs.mtu_auto_fix_enabled)
	)->toggledChanges(
	) | rpl::on_next([=](bool enabled) {
		auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
		next.mtu_auto_fix_enabled = enabled;
		SaveRuntimeWithToast(
			window,
			next,
			enabled ? u"Smart MTU Guard enabled"_q : u"Smart MTU Guard disabled"_q);
	}, container->lifetime());

	const auto mtuLabel = container->lifetime().make_state<rpl::variable<QString>>(
		u"%1 bytes"_q.arg(rs.mtu_target_value));
	AddButtonWithLabel(
		container,
		rpl::single(u"Target MTU Size"_q),
		mtuLabel->value(),
		st::settingsButton,
		{ &st::menuIconEdit }
	)->setClickedCallback([=] {
		const std::vector<int> vals = { 1500, 1492, 1450, 1420, 1400, 1280 };
		const std::vector<QString> opts = {
			u"1500 (Gigabit Standard)"_q,
			u"1492 (PPPoE)"_q,
			u"1450 (LTE / 5G)"_q,
			u"1420 (WireGuard / VPN)"_q,
			u"1400 (Safe Tunnel)"_q,
			u"1280 (IPv6 Minimum)"_q,
		};
		const auto cur = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime().mtu_target_value;
		int initIdx = 0;
		for (int i = 0; i < int(vals.size()); ++i) {
			if (vals[i] == cur) initIdx = i;
		}
		window->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = rpl::single(u"Target MTU Size"_q),
				.options = opts,
				.initialSelection = initIdx,
				.callback = [=](int idx) {
					auto next = ::TeleStream::TeleStreamRuntime::instance().config().get_runtime();
					next.mtu_target_value = vals[std::clamp(idx, 0, int(vals.size()) - 1)];
					*mtuLabel = u"%1 bytes"_q.arg(next.mtu_target_value);
					SaveRuntimeWithToast(
						window,
						next,
						u"Target MTU set to %1 bytes"_q.arg(next.mtu_target_value));
				},
			});
		}));
	});

	AddButtonWithIcon(
		container,
		rpl::single(u"Check & Apply MTU Guard Now"_q),
		st::settingsButton,
		{ &st::menuIconFactcheck }
	)->setClickedCallback([=] {
		const auto res = ::TeleStream::TeleStreamRuntime::instance().applyMtuNow();
		window->showToast(ToQ(res.detail));
	});

	Ui::AddSkip(container);
}

void ShowTeleStreamBox(not_null<Window::Controller*> window) {
	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"TeleStream Engine"_q));
		box->setWidth(st::boxWideWidth);
		box->addButton(rpl::single(u"Done"_q), [=] { box->closeBox(); });
		FillTeleStreamContent(box->verticalLayout(), window);
	}));
}

void AttachTeleStreamShortcuts(not_null<QObject*> app) {
	if (!g_shortcutFilter) {
		g_shortcutFilter = new TeleStreamShortcutFilter(app.get());
		app->installEventFilter(g_shortcutFilter);
	}
	if (::TeleStream::TeleStreamRuntime::instance().showPanelOnStart()) {
		QTimer::singleShot(1200, app.get(), [] {
			if (const auto window = Core::App().activeWindow()) {
				if (const auto session = window->sessionController()) {
					session->showSettings(TeleStreamId());
				} else {
					ShowTeleStreamBox(window);
				}
			}
		});
	}
}

} // namespace Settings
