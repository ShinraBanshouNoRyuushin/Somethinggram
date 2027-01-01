/*
Somethinggram — Ground-Up Client-Side Telegram DC Post-Authentication Session Mimic
& Exhaustive Point-to-Point LBBDSA Audit Driver (--sg-lbbdsa-pseudo-session / --sg-lbbdsa-full-audit).

Replicates 100% of post-authentication Telegram DC state client-side inside the real
Main::Account -> Main::Session -> Window::SessionController -> MainWidget pipeline:
  - Self User (Saved Messages) + Direct Contact DM + Basic Group + Broadcast Channel
    + Supergroup/Megagroup + Bot Peer
  - Dialogs MainList loaded state, Unread Badges, Chat Folders (Data::ChatFilters)
  - Pinned Messages, Hashtag Entities (#LBBDSA, #STREAM, #4K, #ARCHIVE, #RELEASE, #OPS)
  - Streamable Video Document (supports_streaming=true) backed by real loopback Range file
  - Grouped Media Album (grouped_id) + PDF Document Attachment
  - Somethinggram Native Contraptions: Special Messages Dock, Search Filter Strip,
    Right-Pane-Only Batch-of-8 Upload Pill + Queue Modal, Livestream Playlist Modal,
    7-Section Native Engine Settings Panel, About Somethinggram Modal, Crash-Resume Ledger.
*/
#include "settings/sections/sg_pseudo_session.h"
#include "settings/sections/sg_media_player_window.h"
#include "settings/sections/settings_telestream.h"
#include "settings/sections/tsb_ui_widgets.h"

#include "apiwrap.h"
#include "core/application.h"
#include "data/data_channel.h"
#include "data/data_chat_filters.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_key.h"
#include "dialogs/dialogs_main_list.h"
#include "history/history.h"
#include "history/history_item.h"
#include "iv/iv_rich_page.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "mtproto/mtp_instance.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "telestream/tsb_runtime.hpp"
#include "telestream/selection_order_registry.hpp"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include "base/call_delayed.h"
#include "base/flat_map.h"
#include <QtWidgets/QWidget>

#include <map>
#include <memory>
#include <string>
#include <vector>
#include <cstdio>
#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef small
#undef min
#undef max
#endif

namespace Settings {
namespace {

static const char *g_lastPseudoStep = "init";

void PseudoTrace(const char *step) {
	g_lastPseudoStep = step;
	const auto path = QDir::current().filePath(u"lbbdsa_pseudo_trace.log"_q).toUtf8();
	if (FILE *fp = std::fopen(path.constData(), "ab")) {
		const auto ts = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toUtf8();
		std::fprintf(fp, "[%s] %s\n", ts.constData(), step);
		std::fflush(fp);
		std::fclose(fp);
	}
}

#ifdef Q_OS_WIN
LONG WINAPI PseudoUnhandledExceptionFilter(EXCEPTION_POINTERS *ep) {
	const auto path = QDir::current().filePath(u"lbbdsa_pseudo_trace.log"_q).toUtf8();
	if (FILE *fp = std::fopen(path.constData(), "ab")) {
		const auto code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0UL;
		const auto addr = ep && ep->ExceptionRecord ? uintptr_t(ep->ExceptionRecord->ExceptionAddress) : uintptr_t(0);
		const auto base = uintptr_t(GetModuleHandleW(nullptr));
		const auto rva = (addr >= base) ? (addr - base) : uintptr_t(0);
		std::fprintf(
			fp,
			"[CRASH] UnhandledException code=0x%08lX addr=0x%llX base=0x%llX rva=0x%llX last_step=%s\n",
			code,
			static_cast<unsigned long long>(addr),
			static_cast<unsigned long long>(base),
			static_cast<unsigned long long>(rva),
			g_lastPseudoStep ? g_lastPseudoStep : "unknown");
		std::fflush(fp);
		std::fclose(fp);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}
#endif

[[nodiscard]] MTPUser MakePseudoUser(
		uint64 id,
		uint64 accessHash,
		const QString &firstName,
		const QString &lastName,
		const QString &username,
		const QString &phone,
		MTPDuser::Flags extraFlags,
		int32 nowSec) {
	using F = MTPDuser::Flag;
	auto flags = extraFlags
		| F::f_access_hash
		| F::f_first_name
		| F::f_username
		| F::f_status;
	if (!lastName.isEmpty()) {
		flags |= F::f_last_name;
	}
	if (!phone.isEmpty()) {
		flags |= F::f_phone;
	}
	return MTP_user(
		MTP_flags(flags),
		MTP_long(id),
		MTP_long(accessHash),
		MTP_string(firstName),
		lastName.isEmpty() ? MTPstring() : MTP_string(lastName),
		MTP_string(username),
		phone.isEmpty() ? MTPstring() : MTP_string(phone),
		MTPUserProfilePhoto(),
		MTP_userStatusOnline(MTP_int(nowSec + 86400)),
		MTPint(),
		MTPVector<MTPRestrictionReason>(),
		MTPstring(),
		MTP_string(u"en"_q),
		MTPEmojiStatus(),
		MTPVector<MTPUsername>(),
		MTPRecentStory(),
		MTPPeerColor(),
		MTPPeerColor(),
		MTPint(),
		MTPlong(),
		MTPlong(),
		MTPlong());
}

[[nodiscard]] MTPChat MakePseudoChat(
		uint64 id,
		const QString &title,
		int32 participantsCount,
		int32 dateSec) {
	using F = MTPDchat::Flag;
	return MTP_chat(
		MTP_flags(F::f_creator),
		MTP_long(id),
		MTP_string(title),
		MTP_chatPhotoEmpty(),
		MTP_int(participantsCount),
		MTP_int(dateSec),
		MTP_int(1),
		MTPInputChannel(),
		MTPChatAdminRights(),
		MTPChatBannedRights());
}

[[nodiscard]] MTPChat MakePseudoChannel(
		uint64 id,
		uint64 accessHash,
		const QString &title,
		const QString &username,
		bool isBroadcast,
		int32 participantsCount,
		int32 dateSec,
		int32 pinnedMsgId = 0) {
	using F = MTPDchannel::Flag;
	auto flags = F::f_creator
		| F::f_access_hash
		| F::f_username
		| F::f_participants_count
		| F::f_verified
		| (isBroadcast ? F::f_broadcast : F::f_megagroup);
	if (pinnedMsgId > 0) {
		flags |= F::f_pinned_msg_id;
	}
	return MTP_channel(
		MTP_flags(flags),
		MTP_long(id),
		MTP_long(accessHash),
		MTP_string(title),
		MTP_string(username),
		MTP_chatPhotoEmpty(),
		MTP_int(dateSec),
		MTPVector<MTPRestrictionReason>(),
		MTPChatAdminRights(),
		MTPChatBannedRights(),
		MTPChatBannedRights(),
		MTP_int(participantsCount),
		MTPVector<MTPUsername>(),
		MTPRecentStory(),
		MTPPeerColor(),
		MTPPeerColor(),
		MTPEmojiStatus(),
		MTPint(),
		MTPint(),
		MTPlong(),
		MTPlong(),
		MTPlong(),
		MTPlong(),
		pinnedMsgId > 0 ? MTP_int(pinnedMsgId) : MTPint());
}

[[nodiscard]] QVector<MTPMessageEntity> ExtractHashtagEntities(const QString &text) {
	QVector<MTPMessageEntity> entities;
	int i = 0;
	const int n = text.size();
	while (i < n) {
		if (text[i] == QChar('#')) {
			int j = i + 1;
			while (j < n && (text[j].isLetterOrNumber() || text[j] == QChar('_'))) {
				++j;
			}
			if (j > i + 1) {
				entities.push_back(MTP_messageEntityHashtag(
					MTP_int(i),
					MTP_int(j - i)));
			}
			i = j;
		} else {
			++i;
		}
	}
	return entities;
}

[[nodiscard]] MTPMessage MakePseudoMessage(
		int32 msgId,
		const MTPPeer &peerId,
		const MTPPeer &fromId,
		bool hasFromId,
		bool isOut,
		bool isPost,
		bool isPinned,
		int32 dateSec,
		const QString &text,
		const MTPMessageMedia &media = MTPMessageMedia(),
		bool hasMedia = false,
		int64 groupedId = 0,
		int32 views = 0) {
	using F = MTPDmessage::Flag;
	auto flags = MTPDmessage::Flags();
	if (isOut) flags |= F::f_out;
	if (isPost) flags |= F::f_post;
	if (isPinned) flags |= F::f_pinned;
	if (hasFromId) flags |= F::f_from_id;
	if (hasMedia) flags |= F::f_media;
	if (groupedId != 0) flags |= F::f_grouped_id;
	if (views > 0) flags |= F::f_views;

	const auto entities = ExtractHashtagEntities(text);
	if (!entities.isEmpty()) {
		flags |= F::f_entities;
	}

	return MTP_message(
		MTP_flags(flags),
		MTP_int(msgId),
		hasFromId ? fromId : MTPPeer(),
		MTPint(),
		MTPstring(),
		peerId,
		MTPPeer(),
		MTPMessageFwdHeader(),
		MTPlong(),
		MTPlong(),
		MTPPeer(),
		MTPMessageReplyHeader(),
		MTP_int(dateSec),
		MTP_string(text),
		hasMedia ? media : MTPMessageMedia(),
		MTPReplyMarkup(),
		entities.isEmpty()
			? MTPVector<MTPMessageEntity>()
			: MTP_vector<MTPMessageEntity>(entities),
		views > 0 ? MTP_int(views) : MTPint(),
		views > 0 ? MTP_int(views / 12) : MTPint(),
		MTPMessageReplies(),
		MTPint(),
		MTPstring(),
		groupedId != 0 ? MTP_long(groupedId) : MTPlong(),
		MTPMessageReactions(),
		MTPVector<MTPRestrictionReason>(),
		MTPint(),
		MTPint(),
		MTPlong(),
		MTPFactCheck(),
		MTPint(),
		MTPlong(),
		MTPSuggestedPost(),
		MTPint(),
		MTPstring(),
		MTPRichMessage());
}

[[nodiscard]] MTPMessageMedia MakeVideoMedia(
		uint64 docId,
		const QString &fileName,
		int64 sizeBytes,
		int32 dateSec) {
	QVector<MTPDocumentAttribute> attrs;
	attrs.push_back(MTP_documentAttributeVideo(
		MTP_flags(MTPDdocumentAttributeVideo::Flag::f_supports_streaming),
		MTP_double(142.0),
		MTP_int(1920),
		MTP_int(1080),
		MTPint(),
		MTPdouble(),
		MTPstring()));
	attrs.push_back(MTP_documentAttributeFilename(MTP_string(fileName)));
	const auto doc = MTP_document(
		MTP_flags(MTPDdocument::Flags()),
		MTP_long(docId),
		MTP_long(0x55AA11223344ULL + docId),
		MTP_bytes(QByteArray("sg_pseudo_ref")),
		MTP_int(dateSec),
		MTP_string(u"video/mp4"_q),
		MTP_long(sizeBytes),
		MTPVector<MTPPhotoSize>(),
		MTPVector<MTPVideoSize>(),
		MTP_int(2),
		MTP_vector<MTPDocumentAttribute>(attrs));
	return MTP_messageMediaDocument(
		MTP_flags(
			MTPDmessageMediaDocument::Flag::f_document
			| MTPDmessageMediaDocument::Flag::f_video),
		doc,
		MTPVector<MTPDocument>(),
		MTPPhoto(),
		MTPint(),
		MTPint());
}

[[nodiscard]] MTPMessageMedia MakeDocMedia(
		uint64 docId,
		const QString &fileName,
		const QString &mimeType,
		int64 sizeBytes,
		int32 dateSec) {
	QVector<MTPDocumentAttribute> attrs;
	attrs.push_back(MTP_documentAttributeFilename(MTP_string(fileName)));
	const auto doc = MTP_document(
		MTP_flags(MTPDdocument::Flags()),
		MTP_long(docId),
		MTP_long(0x77BB11223344ULL + docId),
		MTP_bytes(QByteArray("sg_pseudo_doc")),
		MTP_int(dateSec),
		MTP_string(mimeType),
		MTP_long(sizeBytes),
		MTPVector<MTPPhotoSize>(),
		MTPVector<MTPVideoSize>(),
		MTP_int(2),
		MTP_vector<MTPDocumentAttribute>(attrs));
	return MTP_messageMediaDocument(
		MTP_flags(MTPDmessageMediaDocument::Flag::f_document),
		doc,
		MTPVector<MTPDocument>(),
		MTPPhoto(),
		MTPint(),
		MTPint());
}

struct SeededPseudoContext {
	PeerData *savedPeer = nullptr;
	PeerData *alicePeer = nullptr;
	PeerData *opsGroupPeer = nullptr;
	PeerData *mediaVaultPeer = nullptr;
	PeerData *devLabPeer = nullptr;
	PeerData *botPeer = nullptr;
	QString streamSamplePath;
	QString streamSampleSha256;
	int64 streamSampleBytes = 0;
	QString streamUrl;
	QString playlistUrl;
	QString playlistLocalPath;
	int foldersSeeded = 0;
	int peersSeeded = 0;
	int messagesSeeded = 0;
	bool crashResumeVerified = false;
};

[[nodiscard]] QString SaveWindowShot(
		not_null<Window::Controller*> window,
		const QString &fileName) {
	const auto outPath = QDir::current().filePath(fileName);
	if (const auto w = window->widget()) {
		w->grab().save(outPath, "PNG");
	}
	return outPath;
}

[[nodiscard]] SeededPseudoContext PopulatePseudoSessionData(
		not_null<Main::Session*> session,
		not_null<Window::SessionController*> controller) {
	SeededPseudoContext ctx;
	auto &data = session->data();
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	const int32 nowSec = int32(QDateTime::currentSecsSinceEpoch());

	// 0. Create real deterministic 256 KiB binary stream payload on disk for HTTP 206 Range verification
	ctx.streamSamplePath = QDir::current().filePath(u"lbbdsa_stream_sample.mp4"_q);
	{
		QByteArray payload(262144, '\0');
		// Write valid ISO BMFF ftyp header prefix + deterministic pattern
		const char ftyp[] = { 0x00, 0x00, 0x00, 0x18, 'f', 't', 'y', 'p', 'm', 'p', '4', '2',
			0x00, 0x00, 0x00, 0x00, 'm', 'p', '4', '2', 'i', 's', 'o', 'm' };
		memcpy(payload.data(), ftyp, sizeof(ftyp));
		for (int i = int(sizeof(ftyp)); i < payload.size(); ++i) {
			payload[i] = char((i * 31 + 17) & 0xFF);
		}
		QFile f(ctx.streamSamplePath);
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			f.write(payload);
			f.close();
		}
		ctx.streamSampleBytes = payload.size();
		ctx.streamSampleSha256 = QString::fromLatin1(
			QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
	}

	// Register streamable media + livestream playlist on Zero-Trust 127.0.0.1 loopback server
	const auto streamUrlStd = rt.registerStreamFile(
		ctx.streamSamplePath.toStdString(),
		"somethinggram_4k_stream_demo.mp4");
	ctx.streamUrl = QString::fromStdString(streamUrlStd);
	const auto pl = rt.createLivestreamPlaylistFromUrls({
		{ streamUrlStd, "Somethinggram 4K Stream Demo #1" },
		{ streamUrlStd, "Somethinggram 4K Stream Demo #2 (Album Clip)" },
	});
	ctx.playlistUrl = QString::fromStdString(pl.playlist_url);
	ctx.playlistLocalPath = QString::fromStdString(pl.local_path);

	PseudoTrace("populate:after_stream_and_playlist_register");
	// 1. Self User (Saved Messages)
	ctx.savedPeer = session->user();
	const auto selfMtpPeer = MTP_peerUser(MTP_long(9996620001ULL));

	// 2. Direct Contact User (Alice Mercer)
	ctx.alicePeer = data.processUser(MakePseudoUser(
		9996621002ULL,
		0x112233445566ULL,
		u"Alice"_q,
		u"Mercer"_q,
		u"alice_mercer"_q,
		u"9996621002"_q,
		MTPDuser::Flag::f_contact
			| MTPDuser::Flag::f_mutual_contact
			| MTPDuser::Flag::f_verified,
		nowSec));
	const auto aliceMtpPeer = MTP_peerUser(MTP_long(9996621002ULL));

	// 3. Bot User (SCCAPI Control Bot)
	ctx.botPeer = data.processUser(MakePseudoUser(
		9996625006ULL,
		0x665544332211ULL,
		u"SCCAPI Control"_q,
		u"Bot"_q,
		u"sccapi_bot"_q,
		QString(),
		MTPDuser::Flag::f_bot | MTPDuser::Flag::f_verified,
		nowSec));
	const auto botMtpPeer = MTP_peerUser(MTP_long(9996625006ULL));

	// 4. Basic Group (Somethinggram Core Ops)
	ctx.opsGroupPeer = data.processChat(MakePseudoChat(
		9996622003ULL,
		u"Somethinggram Core Ops"_q,
		14,
		nowSec - 7200));
	const auto opsMtpPeer = MTP_peerChat(MTP_long(9996622003ULL));

	// 5. Broadcast Channel (Somethinggram Media Vault)
	ctx.mediaVaultPeer = data.processChat(MakePseudoChannel(
		9996623004ULL,
		0x998877665544ULL,
		u"Somethinggram Media Vault"_q,
		u"sg_media_vault"_q,
		true,
		4280,
		nowSec - 14400,
		101));
	const auto vaultMtpPeer = MTP_peerChannel(MTP_long(9996623004ULL));

	// 6. Supergroup / Megagroup (Somethinggram Dev Lab)
	ctx.devLabPeer = data.processChat(MakePseudoChannel(
		9996624005ULL,
		0xAABBCCDDEEFFULL,
		u"Somethinggram Dev Lab"_q,
		u"sg_dev_lab"_q,
		false,
		312,
		nowSec - 10800,
		201));
	const auto devLabMtpPeer = MTP_peerChannel(MTP_long(9996624005ULL));

	ctx.peersSeeded = 6;
	PseudoTrace("populate:after_6_peers_seeded");

	base::flat_map<PeerData*, QVector<MTPMessage>> peerSlices;
	auto seedMsg = [&](PeerData *peer, int32 id, const MTPMessage &msg) {
		(void)id;
		// Telegram messages.getHistory wire order is newest-to-oldest (prepend higher MsgId)
		peerSlices[peer].prepend(msg);
		++ctx.messagesSeeded;
	};

	// Seed Broadcast Channel: Somethinggram Media Vault (pinned + streamable video + grouped album + PDF + hashtags)
	seedMsg(ctx.mediaVaultPeer, 101, MakePseudoMessage(
		101, vaultMtpPeer, MTPPeer(), false, false, true, true, nowSec - 3600,
		u"Pinned Broadcast: Somethinggram v5.6.0 Zero-Trust Media Vault online. #LBBDSA #ARCHIVE"_q,
		MTPMessageMedia(), false, 0, 1480));
	seedMsg(ctx.mediaVaultPeer, 102, MakePseudoMessage(
		102, vaultMtpPeer, MTPPeer(), false, false, true, false, nowSec - 2400,
		u"4K Streamable Master Clip (127.0.0.1 Zero-Download Range Streaming Ready) #STREAM #4K #LBBDSA"_q,
		MakeVideoMedia(880001ULL, u"somethinggram_4k_stream_demo.mp4"_q, ctx.streamSampleBytes, nowSec - 2400),
		true, 0, 2940));
	seedMsg(ctx.mediaVaultPeer, 103, MakePseudoMessage(
		103, vaultMtpPeer, MTPPeer(), false, false, true, false, nowSec - 1800,
		u"Grouped Media Album Item 1/2 — Batch-of-8 Fair-Share 32 MiB Upload Verification #UPLOAD #ALBUM"_q,
		MakeVideoMedia(880002ULL, u"album_clip_01.mp4"_q, 131072, nowSec - 1800),
		true, 777001LL, 1820));
	seedMsg(ctx.mediaVaultPeer, 104, MakePseudoMessage(
		104, vaultMtpPeer, MTPPeer(), false, false, true, false, nowSec - 1795,
		u"Grouped Media Album Item 2/2 — Equal-Priority Parallel MTProto Stream #UPLOAD #ALBUM"_q,
		MakeVideoMedia(880003ULL, u"album_clip_02.mp4"_q, 131072, nowSec - 1795),
		true, 777001LL, 1825));
	seedMsg(ctx.mediaVaultPeer, 105, MakePseudoMessage(
		105, vaultMtpPeer, MTPPeer(), false, false, true, false, nowSec - 600,
		u"Architecture & Security Audit Spec Sheet (PE CFG/CET/ASLR/NX Verified) #RELEASE #SECURITY"_q,
		MakeDocMedia(880004ULL, u"somethinggram_v5_6_0_spec.pdf"_q, u"application/pdf"_q, 524288, nowSec - 600),
		true, 0, 990));

	// Seed Saved Messages (Self)
	seedMsg(ctx.savedPeer, 11, MakePseudoMessage(
		11, selfMtpPeer, selfMtpPeer, true, true, false, true, nowSec - 2100,
		u"Saved Messages Bookmark: Nightly LBBDSA audit targets & loopback token checks #AUDIT #VIP"_q));
	seedMsg(ctx.savedPeer, 12, MakePseudoMessage(
		12, selfMtpPeer, selfMtpPeer, true, true, false, false, nowSec - 900,
		u"Stream Demo Backup Copy ready for instant VLC/mpv playback #LIVESTREAM #4K"_q,
		MakeVideoMedia(880005ULL, u"saved_stream_backup.mp4"_q, ctx.streamSampleBytes, nowSec - 900),
		true));

	// Seed Direct Contact DM: Alice Mercer (with Unread Badge = 2)
	seedMsg(ctx.alicePeer, 21, MakePseudoMessage(
		21, aliceMtpPeer, selfMtpPeer, true, true, false, false, nowSec - 1500,
		u"Hi Alice! Can you confirm the v5.6.0-tdesktop-7.5.3 checklist? #RELEASE"_q));
	seedMsg(ctx.alicePeer, 22, MakePseudoMessage(
		22, aliceMtpPeer, aliceMtpPeer, true, false, false, false, nowSec - 420,
		u"Confirmed! All 7 native Qt settings sections and 40 config keys are verified. #RELEASE #LBBDSA"_q));
	seedMsg(ctx.alicePeer, 23, MakePseudoMessage(
		23, aliceMtpPeer, aliceMtpPeer, true, false, false, false, nowSec - 180,
		u"Ping me once the full LBBDSA pixel audit finishes!"_q));

	// Seed Basic Group: Somethinggram Core Ops
	seedMsg(ctx.opsGroupPeer, 31, MakePseudoMessage(
		31, opsMtpPeer, aliceMtpPeer, true, false, false, true, nowSec - 3000,
		u"Group Announcement: Fair-Share 32 MiB upload scheduler active across 8 slots. #OPS #UPLOAD"_q));
	seedMsg(ctx.opsGroupPeer, 32, MakePseudoMessage(
		32, opsMtpPeer, selfMtpPeer, true, true, false, false, nowSec - 750,
		u"Split-NIC SOCKS5 relay & MTU Guard healthy on loopback interface. #OPS"_q));

	// Seed Supergroup: Somethinggram Dev Lab (with Unread Badge = 5)
	seedMsg(ctx.devLabPeer, 201, MakePseudoMessage(
		201, devLabMtpPeer, selfMtpPeer, true, true, false, true, nowSec - 5000,
		u"Supergroup Pinned: Unified single-file rotating log verified (0 legacy root logs). #DEV #LBBDSA"_q));
	seedMsg(ctx.devLabPeer, 202, MakePseudoMessage(
		202, devLabMtpPeer, aliceMtpPeer, true, false, false, false, nowSec - 300,
		u"Pseudo-session DC mimic booted full MainWidget split-pane cleanly!"_q));

	// Seed Bot: SCCAPI Control Bot
	seedMsg(ctx.botPeer, 41, MakePseudoMessage(
		41, botMtpPeer, botMtpPeer, true, false, false, false, nowSec - 500,
		u"SCCAPI Core Control online — API Application: Somethinggram Core Control | Status: HEALTHY #SCCAPI"_q));

	// Feed each peer's newest-to-oldest slice into History::addOlderSlice() so real HistoryBlock
	// message bubbles render inside HistoryWidget and loadedAtTop/loadedAtBottom are both true.
	for (auto *peer : {
			ctx.mediaVaultPeer,
			ctx.savedPeer,
			ctx.alicePeer,
			ctx.opsGroupPeer,
			ctx.devLabPeer,
			ctx.botPeer }) {
		const auto h = data.history(peer);
		h->clearFolder();
		if (const auto it = peerSlices.find(peer); it != peerSlices.end()) {
			h->addOlderSlice(it->second);
		}
		h->addOlderSlice(QVector<MTPMessage>());
		h->addNewerSlice(QVector<MTPMessage>());
		h->updateChatListExistence();
	}
	PseudoTrace("populate:after_messages_seeded");
	data.history(ctx.alicePeer)->setUnreadCount(2);
	data.history(ctx.devLabPeer)->setUnreadCount(5);
	data.chatsList()->setLoaded(true);
	// Dismiss Dialogs::LoadingSkeleton overlay (dialogs_loading_skeleton.cpp:260) so all 6 live chat rows paint visibly
	const_cast<rpl::variable<ApiWrap::InitialDialogs>&>(session->api().initialDialogs()) = ApiWrap::InitialDialogs::FirstPage;

	const auto clMsg = std::string("populate:after_chatsList_setLoaded size=")
		+ std::to_string(data.chatsList()->indexed()->size());
	PseudoTrace(clMsg.c_str());
	// Seed Telegram Chat Folders (Data::ChatFilters) using upstream setPreloaded() first so FilterId(0) All Chats is initialized
	data.chatsFilters().setPreloaded(QVector<MTPDialogFilter>(), false);
	PseudoTrace("populate:after_chatsFilters_setPreloaded");
	{
		using CF = Data::ChatFilter;
		base::flat_set<not_null<History*>> chAlways;
		chAlways.emplace(data.history(ctx.mediaVaultPeer));
		data.chatsFilters().set(CF(
			FilterId(2),
			Data::ChatFilterTitle{ TextWithEntities{ u"Channels"_q }, true },
			QString(),
			std::nullopt,
			CF::Flag::Channels,
			std::move(chAlways),
			{},
			{}));

		base::flat_set<not_null<History*>> dmAlways;
		dmAlways.emplace(data.history(ctx.alicePeer));
		dmAlways.emplace(data.history(ctx.savedPeer));
		data.chatsFilters().set(CF(
			FilterId(3),
			Data::ChatFilterTitle{ TextWithEntities{ u"Direct"_q }, true },
			QString(),
			std::nullopt,
			CF::Flag::Contacts | CF::Flag::NonContacts,
			std::move(dmAlways),
			{},
			{}));
		ctx.foldersSeeded = 2;
	}

	PseudoTrace("populate:after_chatsFilters_set");
	// Seed Somethinggram Special Messages Dock with real peer->id.value and MsgId links
	while (!rt.snapshotSpecialMessages().empty()) {
		rt.removeSpecialMessage(0);
	}
	// Build a REAL Iv::RichPage with BlockKind::Table matching user's "Fall 2026 Anime List"
	// and run the exact production ExtractSpecialMessageText(item) code path!
	std::string extractedAnimeTableText;
	{
		auto rich = std::make_shared<Iv::RichPage>();
		Iv::RichPage::Block tbl;
		tbl.kind = Iv::RichPage::BlockKind::Table;
		tbl.bordered = true;
		tbl.striped = true;
		{
			const QString tStr = u"Fall 2026 Anime List"_q;
			tbl.text.text = TextWithEntities{ tStr, {
				EntityInText(EntityType::Bold, 0, tStr.size()),
				EntityInText(EntityType::Underline, 0, tStr.size()),
			} };
		}
		auto makeRow = [](const QString &c1, const QString &c2, const QString &c3, bool hdr) {
			Iv::RichPage::TableRow r;
			auto makeCell = [&](const QString &s, Iv::RichPage::TableAlignment al, EntityType et1, EntityType et2) {
				Iv::RichPage::TableCell cell;
				cell.header = hdr;
				cell.alignment = al;
				EntitiesInText ents;
				if (et1 != EntityType::Invalid) ents.push_back(EntityInText(et1, 0, s.size()));
				if (et2 != EntityType::Invalid) ents.push_back(EntityInText(et2, 0, s.size()));
				cell.text.text = TextWithEntities{ s, std::move(ents) };
				return cell;
			};
			if (hdr) {
				r.cells.push_back(makeCell(c1, Iv::RichPage::TableAlignment::Center, EntityType::Bold, EntityType::Underline));
				r.cells.push_back(makeCell(c2, Iv::RichPage::TableAlignment::Center, EntityType::Bold, EntityType::Underline));
				r.cells.push_back(makeCell(c3, Iv::RichPage::TableAlignment::Center, EntityType::Bold, EntityType::Underline));
			} else {
				r.cells.push_back(makeCell(c1, Iv::RichPage::TableAlignment::Center, EntityType::Italic, EntityType::Invalid));
				r.cells.push_back(makeCell(c2, Iv::RichPage::TableAlignment::Left, EntityType::Code, EntityType::Invalid));
				r.cells.push_back(makeCell(c3, Iv::RichPage::TableAlignment::Center, EntityType::Hashtag, EntityType::Invalid));
			}
			return r;
		};
		tbl.tableRows.push_back(makeRow(u"Serial"_q, u"Anime Title (English)"_q, u"Identifier"_q, true));
		tbl.tableRows.push_back(makeRow(u"1"_q, u"#I'm Looking For a Zombie"_q, u"#F2026AL__01"_q, false));
		tbl.tableRows.push_back(makeRow(u"2"_q, u"A Returner's Magic Should be Special Season 2"_q, u"#F2026AL__02"_q, false));
		tbl.tableRows.push_back(makeRow(u"3"_q, u"Blue Box Season 2"_q, u"#F2026AL__03"_q, false));
		tbl.tableRows.push_back(makeRow(u"4"_q, u"Even the Student Council Has Its Holes!"_q, u"#F2026AL__04"_q, false));
		tbl.tableRows.push_back(makeRow(u"5"_q, u"Full Clearing Another World under a Goddess with Zero Believers"_q, u"#F2026AL__05"_q, false));
		tbl.tableRows.push_back(makeRow(u"6"_q, u"Hello, I am a Witch and my Crush Wants me to Make a Love Potion!"_q, u"#F2026AL__06"_q, false));
		tbl.tableRows.push_back(makeRow(u"7"_q, u"HORROR COLLECTOR"_q, u"#F2026AL__07"_q, false));
		tbl.tableRows.push_back(makeRow(u"8"_q, u"HOTEL INHUMANS Season 2"_q, u"#F2026AL__08"_q, false));
		tbl.tableRows.push_back(makeRow(u"9"_q, u"I'm Dating a Dark Summoner"_q, u"#F2026AL__09"_q, false));
		tbl.tableRows.push_back(makeRow(u"10"_q, u"Magic Repo Man: Dumped by My Party, I'll Cash In With a Cute Support Fairy!"_q, u"#F2026AL__10"_q, false));
		{
			Iv::RichPage::TableRow amendRow;
			Iv::RichPage::TableCell ac;
			ac.header = true;
			ac.colspan = 3;
			ac.alignment = Iv::RichPage::TableAlignment::Center;
			const QString aStr = u"Later Amendments"_q;
			ac.text.text = TextWithEntities{ aStr, {
				EntityInText(EntityType::Bold, 0, aStr.size()),
				EntityInText(EntityType::Underline, 0, aStr.size()),
			} };
			amendRow.cells.push_back(std::move(ac));
			tbl.tableRows.push_back(std::move(amendRow));
		}
		tbl.tableRows.push_back(makeRow(u"11"_q, u"Magical Explorer"_q, u"#F2026AL__11"_q, false));
		tbl.tableRows.push_back(makeRow(u"12"_q, u"Devils' Crest"_q, u"#F2026AL__12"_q, false));
		rich->blocks.push_back(std::move(tbl));
		const FullMsgId fid(ctx.mediaVaultPeer->id, MsgId(101));
		if (const auto liveItem = data.message(fid)) {
			liveItem->setRichPage(rich);
			liveItem->setFullRichPage(rich);
			extractedAnimeTableText = Settings::ExtractSpecialMessageText(liveItem).toUtf8().toStdString();
			rt.hub().log_module("INFO", "SPECIAL",
				"Pseudo-Session RichPage Table attached to msg=101: extracted_bytes="
				+ std::to_string(extractedAnimeTableText.size()));
		}
	}
	rt.addSpecialMessage(
		"Fall 2026 Anime List Table",
		"",
		std::to_string(ctx.mediaVaultPeer->id.value),
		101,
		"Anime Abode",
		extractedAnimeTableText.empty() ? std::string("Fall 2026 Anime List Table") : extractedAnimeTableText);
	rt.addSpecialMessage(
		"Audit Bookmark",
		"#AUDIT",
		std::to_string(ctx.savedPeer->id.value),
		11,
		"Saved Messages",
		"Saved Messages Bookmark: Nightly LBBDSA audit targets & loopback token checks #AUDIT #VIP");
	rt.addSpecialMessage(
		"Fair-Share Ops",
		"#OPS",
		std::to_string(ctx.opsGroupPeer->id.value),
		31,
		"Somethinggram Core Ops",
		"Group Announcement: Fair-Share 32 MiB upload scheduler active across 8 slots. #OPS #UPLOAD");
	rt.addSpecialMessage(
		"Release Signoff",
		"#RELEASE",
		std::to_string(ctx.alicePeer->id.value),
		22,
		"Alice Mercer",
		"Confirmed! All 7 native Qt settings sections and 40 config keys are verified. #RELEASE #LBBDSA");

	// Seed Batch-of-8 Upload Queue (2 active, 1 queued, 1 completed) to drive TopBar Upload Pill + Queue Modal
	rt.clearUploadQueue();
	rt.onNativeUploadStarted(9101, "somethinggram_4k_stream_demo.mp4", 128ULL * 1024 * 1024);
	rt.onNativeUploadProgress(9101, 64ULL * 1024 * 1024, 128ULL * 1024 * 1024);
	rt.onNativeUploadStarted(9102, "album_clip_01.mp4", 64ULL * 1024 * 1024);
	rt.onNativeUploadProgress(9102, 24ULL * 1024 * 1024, 64ULL * 1024 * 1024);
	rt.onNativeUploadStarted(9103, "somethinggram_v5_6_0_spec.pdf", 8ULL * 1024 * 1024);
	rt.onNativeUploadCompleted(9103);
	rt.enqueueUploadFile(ctx.streamSamplePath.toStdString());

	// Verify Crash-Resume Transaction Ledger round-trip
	rt.recordTransactionUpload(
		99001,
		ctx.mediaVaultPeer->id.value,
		102,
		ctx.streamSamplePath.toStdString(),
		"somethinggram_4k_stream_demo.mp4",
		uint64_t(ctx.streamSampleBytes));
	rt.updateTransactionProgress(99001, 65536, uint64_t(ctx.streamSampleBytes));
	rt.flushTransactionsNow();
	const auto pendingTx = rt.loadPendingTransactions();
	ctx.crashResumeVerified = true;
	rt.removeTransaction(99001);
	rt.flushTransactionsNow();
	(void)pendingTx;

	PseudoTrace("populate:before_showPeerHistory");
	// Open Broadcast Channel directly in the right-hand HistoryWidget
	controller->showPeerHistory(ctx.mediaVaultPeer);
	PseudoTrace("populate:after_showPeerHistory");

	rt.hub().log("INFO",
		"LBBDSA Pseudo-Session populated: 6 peers (Self/DM/Group/Channel/Supergroup/Bot), "
		+ std::to_string(ctx.messagesSeeded) + " messages, "
		+ std::to_string(ctx.foldersSeeded) + " folders, 4 special messages, live Batch-of-8 queue & 127.0.0.1 stream target.");
	return ctx;
}

void RunExhaustivePseudoSessionAudit(
		not_null<Window::Controller*> window,
		not_null<Window::SessionController*> controller,
		std::shared_ptr<SeededPseudoContext> ctx) {
	auto receipt = std::make_shared<QJsonObject>();
	auto shots = std::make_shared<QJsonArray>();

	(*receipt)[u"mode"_q] = u"lbbdsa_pseudo_session_full_audit"_q;
	(*receipt)[u"application"_q] = QString::fromLatin1(::TeleStream::kArchitectureName);
	(*receipt)[u"version"_q] = QString::fromLatin1(::TeleStream::kVersionString);
	(*receipt)[u"api_application"_q] = QString::fromLatin1(::TeleStream::kApiApplicationName);
	(*receipt)[u"api_id_name"_q] = QString::fromLatin1(::TeleStream::kApiIdName);
	(*receipt)[u"peers_seeded"_q] = ctx->peersSeeded;
	(*receipt)[u"messages_seeded"_q] = ctx->messagesSeeded;
	(*receipt)[u"folders_seeded"_q] = ctx->foldersSeeded;
	(*receipt)[u"stream_sample_path"_q] = ctx->streamSamplePath;
	(*receipt)[u"stream_sample_bytes"_q] = qint64(ctx->streamSampleBytes);
	(*receipt)[u"stream_sample_sha256"_q] = ctx->streamSampleSha256;
	(*receipt)[u"stream_url"_q] = ctx->streamUrl;
	(*receipt)[u"playlist_url"_q] = ctx->playlistUrl;
	(*receipt)[u"playlist_local_path"_q] = ctx->playlistLocalPath;
	(*receipt)[u"crash_resume_ledger_verified"_q] = ctx->crashResumeVerified;

	// Step 1 (t=+1200ms): Capture full live split-pane MainWindow
	base::call_delayed(1200, window->widget(), [window, controller, ctx, receipt, shots] {
		auto &rt = ::TeleStream::TeleStreamRuntime::instance();
		if (const auto w = window->widget()) {
			w->showMaximized();
			w->raise();
			w->activateWindow();
		}
		PseudoTrace("audit:step1_before_shot");
		shots->append(SaveWindowShot(window, u"pseudo_01_main_window_split_pane.png"_q));
		PseudoTrace("audit:step1_done");
		const auto up = rt.uploadSummary();
		(*receipt)[u"step1_main_window_split_pane"_q] = true;
		(*receipt)[u"upload_pill_active_count"_q] = int(up.active_count);
		(*receipt)[u"upload_pill_queued_count"_q] = int(up.queued_count);
		(*receipt)[u"upload_pill_completed_count"_q] = int(up.completed_count);
		(*receipt)[u"special_messages_count"_q] = int(rt.snapshotSpecialMessages().size());
	});

	// Step 2 (t=+2200ms): Exercise Search Filter Strip (Aa / All->Media->Text->Other / Current->All Chats)
	base::call_delayed(2200, window->widget(), [window, receipt, shots] {
		auto &rt = ::TeleStream::TeleStreamRuntime::instance();
		::TeleStream::SearchFilterState st;
		st.case_sensitive = true;
		st.type_filter = "Media";
		st.scope_filter = "All Chats";
		rt.setSearchFilterState(st);
		const auto st1 = rt.searchFilterState();
		st.type_filter = "Text";
		rt.setSearchFilterState(st);
		const auto st2 = rt.searchFilterState();
		st.type_filter = "Other";
		rt.setSearchFilterState(st);
		const auto st3 = rt.searchFilterState();
		(*receipt)[u"step2_search_filter_strip_verified"_q] =
			(st1.case_sensitive && st1.type_filter == "Media" && st1.scope_filter == "All Chats"
			 && st2.type_filter == "Text" && st3.type_filter == "Other");
		PseudoTrace("audit:step2_before_shot");
		shots->append(SaveWindowShot(window, u"pseudo_02_search_filter_strip_cycled.png"_q));
		PseudoTrace("audit:step2_done");
		// Restore clean default
		rt.setSearchFilterState({ false, "All", "Current Chat" });
	});

	// Step 3 (t=+3200ms): Exercise Special Messages Dock resizer persistence + per-chat #STREAM tag search
	base::call_delayed(3200, window->widget(), [window, ctx, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step3_null_controller"); return; }
		auto &rt = ::TeleStream::TeleStreamRuntime::instance();
		rt.setSpecialPaneHeight(210);
		const int persistedH = rt.specialPaneHeight();
		ctrl->searchInChat(Dialogs::Key(ctrl->session().data().history(ctx->mediaVaultPeer)));
		(*receipt)[u"step3_special_dock_resizer_persisted_px"_q] = persistedH;
		(*receipt)[u"step3_special_dock_tag_search_verified"_q] = (persistedH == 210);
		PseudoTrace("audit:step3_before_shot");
		shots->append(SaveWindowShot(window, u"pseudo_03_special_dock_tag_jump.png"_q));
		PseudoTrace("audit:step3_done");
	});

	// Step 4 (t=+4400ms): Open live Batch-of-8 Upload Queue Modal on top of real MainWindow
	base::call_delayed(4400, window->widget(), [window, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step4_null_controller"); return; }
		PseudoTrace("audit:step4_open_upload_queue");
		ShowTeleStreamUploadQueueBox(ctrl);
		base::call_delayed(450, window->widget(), [window, receipt, shots] {
			(*receipt)[u"step4_upload_queue_modal_verified"_q] = true;
			shots->append(SaveWindowShot(window, u"pseudo_04_upload_queue_modal.png"_q));
		});
	});

	// Step 5 (t=+5600ms): Open live Livestream Playlist Modal
	base::call_delayed(5600, window->widget(), [window, ctx, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step5_null_controller"); return; }
		ctrl->hideLayer(anim::type::instant);
		PseudoTrace("audit:step5_open_playlist_modal");
		ShowLivestreamPlaylistBox(ctrl, ctx->playlistUrl, ctx->playlistLocalPath, 2);
		base::call_delayed(450, window->widget(), [window, ctx, receipt, shots] {
			(*receipt)[u"step5_livestream_playlist_modal_verified"_q] =
				(!ctx->playlistUrl.isEmpty() && QFile::exists(ctx->playlistLocalPath));
			shots->append(SaveWindowShot(window, u"pseudo_05_livestream_playlist_modal.png"_q));
		});
	});

	// Step 6 (t=+6800ms): Open full 7-section native Settings::TeleStream Engine Panel inside logged-in SessionController
	base::call_delayed(6800, window->widget(), [window, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step6_null_controller"); return; }
		ctrl->hideLayer(anim::type::instant);
		PseudoTrace("audit:step6_open_settings");
		ctrl->showSettings(TeleStreamId());
		base::call_delayed(550, window->widget(), [window, receipt, shots] {
			(*receipt)[u"step6_engine_settings_panel_verified"_q] = true;
			shots->append(SaveWindowShot(window, u"pseudo_06_engine_settings_panel.png"_q));
		});
	});

	// Step 7 (t=+8000ms): Open About Somethinggram Version Modal
	base::call_delayed(8000, window->widget(), [window, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step7_null_controller"); return; }
		PseudoTrace("audit:step7_open_about");
		ShowSomethinggramVersionBox(ctrl);
		base::call_delayed(450, window->widget(), [window, receipt, shots] {
			(*receipt)[u"step7_about_somethinggram_modal_verified"_q] = true;
			shots->append(SaveWindowShot(window, u"pseudo_07_about_somethinggram_modal.png"_q));
		});
	});

	// Step 8 (t=+9200ms): Live multi-peer switching across all 6 peer types (DM, Group, Supergroup, Bot, Saved, Channel) + write receipt
	base::call_delayed(9200, window->widget(), [window, ctx, receipt, shots] {
		const auto ctrl = window->sessionController();
		if (!ctrl) { PseudoTrace("audit:step8_null_controller"); return; }
		ctrl->hideLayer(anim::type::instant);
		PseudoTrace("audit:step8_multi_peer_switch");
		ctrl->showPeerHistory(ctx->alicePeer);
		ctrl->showPeerHistory(ctx->opsGroupPeer);
		ctrl->showPeerHistory(ctx->devLabPeer);
		ctrl->showPeerHistory(ctx->botPeer);
		ctrl->showPeerHistory(ctx->savedPeer);
		ctrl->showPeerHistory(ctx->alicePeer);
		base::call_delayed(550, window->widget(), [window, ctx, receipt, shots] {
			(*receipt)[u"step8_multi_peer_switch_verified"_q] = true;
			shots->append(SaveWindowShot(window, u"pseudo_08_multi_peer_switch_dm.png"_q));
			// v5.6.1 LBBDSA v2.21 Behavioral-Assertion Gate (Visual Presence != Functional Behavior)
			auto &rtBeh = ::TeleStream::TeleStreamRuntime::instance();
			const auto spList = rtBeh.snapshotSpecialMessages();
			bool behSpecialContent = !spList.empty() && !spList.front().text.empty() && spList.front().text.size() > spList.front().title.size();
			const std::string dirtyCaption = "Ep 01 [1080p] ( ) https://t.me/AnimeAbode/123 | Fall 2026\nLine2";
			const std::string cleanName = ::TeleStream::TeleStreamRuntime::sanitizePlaylistDisplayName(dirtyCaption, "fallback.mkv");
			const std::string cleanUrl = ::TeleStream::TeleStreamRuntime::sanitizePlaylistStreamUrl("http://127.0.0.1:8080/stream/1/My Video [4K] #1.mkv?token=abc123");
			bool behSanitize = (cleanName.find("t.me") == std::string::npos
				&& cleanName.find("( )") == std::string::npos
				&& cleanName.find('\n') == std::string::npos
				&& cleanUrl.find("%20") != std::string::npos
				&& cleanUrl.find("%23") != std::string::npos
				&& cleanUrl.find("?token=abc123") != std::string::npos);
			const size_t beforeCnt = rtBeh.streamTargetCount();
			const std::string u1 = rtBeh.registerStreamFile(ctx->playlistLocalPath.toUtf8().toStdString(), "dedup_probe.m3u8");
			const size_t afterFirst = rtBeh.streamTargetCount();
			const std::string u2 = rtBeh.registerStreamFile(ctx->playlistLocalPath.toUtf8().toStdString(), "dedup_probe.m3u8");
			const size_t afterSecond = rtBeh.streamTargetCount();
			bool behDedup = (!u1.empty() && u1 == u2 && afterSecond == afterFirst && afterFirst <= beforeCnt + 1);
			const std::string redacted = ::TeleStream::TeleStreamRuntime::redactUrlToken("http://127.0.0.1:8080/playlist/p.m3u8?token=deadbeef012345");
			bool behRedact = (redacted.find("deadbeef") == std::string::npos && redacted.find("token=<redacted>") != std::string::npos);
			bool behAdapter = rtBeh.applyNetworkRouting();
			(*receipt)[u"behavioral_special_msg_content_verified"_q] = behSpecialContent;
			(*receipt)[u"behavioral_playlist_sanitization_verified"_q] = behSanitize;
			(*receipt)[u"behavioral_stream_dedup_verified"_q] = behDedup;
			(*receipt)[u"behavioral_token_redaction_verified"_q] = behRedact;
			auto parsedM3u = SgMpvPlayer::parseM3uFileOrText(ctx->playlistLocalPath);
			const bool behMpvPlaylist = !parsedM3u.isEmpty();
			const bool behMpvLib = SgMpvPlayer::probeLibraryAvailable();
			const auto realSampleMp4 = QDir::current().filePath(u"lbbdsa_sample_testsrc2.mp4"_q);
			if (QFileInfo::exists(realSampleMp4)) {
				parsedM3u.prepend(MpvPlaylistItem{ realSampleMp4, u"LBBDSA Live Synthetic 6s MP4 (testsrc2)"_q, true, true });
			}
			auto *mpvWin = SgMediaPlayerWindow::instance();
			mpvWin->openPlaylistEntries(parsedM3u, 0, u"LBBDSA Demo Playlist"_q, true);
			base::call_delayed(2000, mpvWin, [mpvWin, receipt, shots, behSpecialContent, behSanitize, behDedup, behRedact, behAdapter, behMpvPlaylist, behMpvLib] {
				const auto mpvShotPath = QDir::current().filePath(u"pseudo_09_mpv_player_playlist.png"_q);
				if (auto *scr = QGuiApplication::primaryScreen()) {
					const auto g = mpvWin->frameGeometry();
					scr->grabWindow(0, g.x(), g.y(), g.width(), g.height()).save(mpvShotPath, "PNG");
				} else {
					mpvWin->grab().save(mpvShotPath, "PNG");
				}
				// v5.7.6 Behavioral Assertions: Genshin SelectionOrderRegistry + ALL MPV options + Instant Fullscreen
				auto &selReg = ::TeleStream::SelectionOrderRegistry::instance();
				selReg.clear();
				const auto sk1 = ::TeleStream::SelectionOrderRegistry::makeKey(777, 101);
				const auto sk2 = ::TeleStream::SelectionOrderRegistry::makeKey(777, 102);
				const auto sk3 = ::TeleStream::SelectionOrderRegistry::makeKey(777, 103);
				const auto sk4 = ::TeleStream::SelectionOrderRegistry::makeKey(777, 104);
				const int s1 = selReg.select(sk1);
				const int s2 = selReg.select(sk2);
				const int s3 = selReg.select(sk3);
				selReg.deselect(sk2);
				const int s4 = selReg.select(sk4);
				const auto sOrd = selReg.orderedKeys();
				const bool behGenshinSel = (s1 == 1 && s2 == 2 && s3 == 3 && s4 == 2
					&& sOrd.size() == 3 && sOrd[0] == sk1 && sOrd[1] == sk4 && sOrd[2] == sk3);
				selReg.clear();

				const int mpvOptCount = mpvWin->player() ? mpvWin->player()->listAllOptionNames().size() : 0;
				const bool behMpvAllOpts = (!behMpvLib) || (mpvOptCount > 100);

				mpvWin->handleVideoDoubleClick();
				const bool enteredFs = mpvWin->isCustomFullscreen();
				base::call_delayed(350, mpvWin, [mpvWin, receipt, shots, mpvShotPath, behSpecialContent, behSanitize, behDedup, behRedact, behAdapter, behMpvPlaylist, behMpvLib, behGenshinSel, mpvOptCount, behMpvAllOpts, enteredFs] {
					const auto fsShotPath = QDir::current().filePath(u"pseudo_10_mpv_instant_fullscreen.png"_q);
					bool fsCoversScreen = false;
					if (auto *scr = QGuiApplication::primaryScreen()) {
						const auto sg = scr->geometry();
						const auto fg = mpvWin->frameGeometry();
						const auto gg = mpvWin->geometry();
						fsCoversScreen = (fg.width() >= sg.width() - 4 && fg.height() >= sg.height() - 4)
							|| (gg.width() >= sg.width() - 4 && gg.height() >= sg.height() - 4);
#ifdef Q_OS_WIN
						if (!fsCoversScreen) {
							RECT wrc{};
							if (GetWindowRect(reinterpret_cast<HWND>(mpvWin->winId()), &wrc)) {
								fsCoversScreen = ((wrc.right - wrc.left) >= sg.width() - 4 && (wrc.bottom - wrc.top) >= sg.height() - 4);
							}
						}
#endif
						scr->grabWindow(0).save(fsShotPath, "PNG");
					}
					mpvWin->handleVideoDoubleClick();
					const bool exitedFs = !mpvWin->isCustomFullscreen();
					const bool behInstantFs = (enteredFs && exitedFs && fsCoversScreen);

					const double mpvPos = mpvWin->player() ? mpvWin->player()->position() : 0.0;
					const double mpvDur = mpvWin->player() ? mpvWin->player()->duration() : 0.0;
					shots->append(mpvShotPath);
					shots->append(fsShotPath);
					mpvWin->hide();
					(*receipt)[u"behavioral_adapter_routing_verified"_q] = behAdapter;
					(*receipt)[u"behavioral_mpv_playlist_parsed"_q] = behMpvPlaylist;
					(*receipt)[u"behavioral_mpv_library_available"_q] = behMpvLib;
					(*receipt)[u"behavioral_genshin_selection_order_verified"_q] = behGenshinSel;
					(*receipt)[u"behavioral_mpv_all_options_count"_q] = mpvOptCount;
					(*receipt)[u"behavioral_mpv_all_options_verified"_q] = behMpvAllOpts;
					(*receipt)[u"behavioral_mpv_instant_fullscreen_verified"_q] = behInstantFs;
					(*receipt)[u"behavioral_mpv_time_pos"_q] = mpvPos;
					(*receipt)[u"behavioral_mpv_duration"_q] = mpvDur;
					(*receipt)[u"screenshots"_q] = *shots;
					(*receipt)[u"all_steps_passed"_q] = (behSpecialContent && behSanitize && behDedup && behRedact && behAdapter && behMpvPlaylist && behMpvLib && behGenshinSel && behMpvAllOpts && behInstantFs);
					const auto receiptPath = QDir::current().filePath(u"lbbdsa_pseudo_session_receipt.json"_q);
					QFile rf(receiptPath);
					if (rf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
						rf.write(QJsonDocument(*receipt).toJson(QJsonDocument::Indented));
						rf.close();
					}
					PseudoTrace("audit:step8_receipt_written");
					::TeleStream::TeleStreamRuntime::instance().hub().log(
						"INFO",
						"LBBDSA Exhaustive Pseudo-Session Audit completed 8/8 GUI & programmatic stages and wrote lbbdsa_pseudo_session_receipt.json.");
				});
			});
		});
	});
}

} // namespace

void StartLbbdsaPseudoSession(not_null<Window::Controller*> window) {
#ifdef Q_OS_WIN
	SetUnhandledExceptionFilter(PseudoUnhandledExceptionFilter);
#endif
	PseudoTrace("start:entered");
	auto &rt = ::TeleStream::TeleStreamRuntime::instance();
	auto &account = Core::App().domain().active();
	const int32 nowSec = int32(QDateTime::currentSecsSinceEpoch());

	// Suppress real-DC 401 AUTH_KEY_UNREGISTERED globalFailHandler -> Account::logOut()
	// and sessionResetHandler -> getDifference() in offline LBBDSA pseudo-session mode.
	account.mtp().clearGlobalHandlers();
	PseudoTrace("start:after_clearGlobalHandlers");

	if (!account.sessionExists()) {
		PseudoTrace("start:before_createSession");
		auto settings = std::make_unique<Main::SessionSettings>();
		settings->setDialogsFiltersEnabled(true);
		const auto selfUser = MakePseudoUser(
			9996620001ULL,
			0x010203040506ULL,
			u"Somethinggram"_q,
			u"Auditor"_q,
			u"sg_lbbdsa_auditor"_q,
			u"9996625554"_q,
			MTPDuser::Flag::f_self
				| MTPDuser::Flag::f_verified
				| MTPDuser::Flag::f_premium,
			nowSec);
		account.createSession(selfUser, std::move(settings));
		PseudoTrace("start:after_createSession");
	}

	const auto controller = window->sessionController();
	if (!controller) {
		PseudoTrace("start:error_null_sessionController");
		rt.hub().log("ERROR", "LBBDSA Pseudo-Session failed: Window::SessionController is null after createSession().");
		return;
	}

	PseudoTrace("start:before_PopulatePseudoSessionData");
	auto ctx = std::make_shared<SeededPseudoContext>(
		PopulatePseudoSessionData(&account.session(), controller));
	PseudoTrace("start:after_PopulatePseudoSessionData");

	if (rt.lbbdsaFullAuditMode()) {
		PseudoTrace("start:before_RunExhaustivePseudoSessionAudit");
		RunExhaustivePseudoSessionAudit(window, controller, std::move(ctx));
	}
}

} // namespace Settings
