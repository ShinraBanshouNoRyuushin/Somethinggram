#pragma once
#include <string_view>

namespace tsb::assets {

inline constexpr char kTgFeedAndQueueJsBuf[] = R"TSBTG(
(function () {
  if (window.__tsbTgEngineInit) return;
  window.__tsbTgEngineInit = true;

  // =========================================================================
  // 1. Ironclad Browser Right-Click Suppression (keeps custom contextmenu API)
  // =========================================================================
  window.TSBContextMenu = window.TSBContextMenu || {
    handlers: [],
    register(selector, fn) { this.handlers.push({ selector, fn }); }
  };
  document.addEventListener('contextmenu', function (e) {
    for (const h of window.TSBContextMenu.handlers) {
      const target = e.target && e.target.closest ? e.target.closest(h.selector) : null;
      if (target) {
        e.preventDefault();
        h.fn(e, target);
        return;
      }
    }
    if (!e.defaultPrevented) e.preventDefault();
  }, false);

  const SVG_X = '<svg viewBox="0 0 16 16" width="11" height="11" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round"><path d="M4 4l8 8M12 4l-8 8"/></svg>';
  const SVG_CHECK = '<svg viewBox="0 0 16 16" width="12" height="12" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M3 8.5l3.2 3.2L13 4.5"/></svg>';
  const SVG_PLAY = '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><path d="M4.5 2.8l9 5.2-9 5.2V2.8z"/></svg>';

  // =========================================================================
  // 2. Global Polish + 7 Item Views + Right-Aligned Actions + Upload HUD CSS
  // =========================================================================
  const CSS = `
    /* Fix crude native OS X buttons inside search tag pills across the entire GUI */
    .channel-search-tags, #channel-search-tags {
      display: inline-flex !important; align-items: center !important; gap: 6px !important; flex-wrap: wrap !important;
    }
    .channel-search-tag, .search-tag, .query-tag, .tag-chip {
      display: inline-flex !important; align-items: center !important; gap: 6px !important;
      padding: 3px 6px 3px 10px !important; border-radius: 999px !important;
      background: linear-gradient(135deg, #e94560, #d63653) !important;
      color: #ffffff !important; font-size: 12px !important; font-weight: 600 !important;
      border: 1px solid rgba(255,255,255,0.18) !important;
      box-shadow: 0 2px 8px rgba(233, 69, 96, 0.28) !important;
      max-width: none !important; overflow: visible !important; line-height: 1.2 !important;
    }
    .channel-search-tag button, .search-tag button, .query-tag button, .tag-chip button,
    .channel-search-tag .remove-tag, .tsb-pill-x {
      appearance: none !important; -webkit-appearance: none !important;
      display: inline-flex !important; align-items: center !important; justify-content: center !important;
      width: 18px !important; height: 18px !important; min-width: 18px !important;
      padding: 0 !important; margin: 0 !important;
      border-radius: 50% !important; border: none !important;
      background: rgba(255, 255, 255, 0.22) !important; color: #ffffff !important;
      font-size: 11px !important; font-weight: 700 !important; line-height: 1 !important;
      cursor: pointer !important; transition: background 0.14s ease, transform 0.12s ease !important;
      flex-shrink: 0 !important;
    }
    .channel-search-tag button:hover, .search-tag button:hover, .query-tag button:hover,
    .tag-chip button:hover, .tsb-pill-x:hover {
      background: rgba(15, 23, 42, 0.48) !important; transform: scale(1.1) !important;
    }

    /* Sleek global close buttons */
    .tsb-auth-close, .tsb-uq-close {
      display: inline-flex !important; align-items: center !important; justify-content: center !important;
      width: 28px !important; height: 28px !important; border-radius: 50% !important;
      background: rgba(255,255,255,0.08) !important; color: #cbd5e1 !important;
      border: 1px solid rgba(255,255,255,0.12) !important; cursor: pointer !important;
      transition: all 0.14s ease !important; padding: 0 !important;
    }
    .tsb-auth-close:hover, .tsb-uq-close:hover {
      background: #e94560 !important; border-color: #e94560 !important; color: #fff !important;
    }

    #channel-items {
      position: relative !important;
      user-select: none !important;
      -webkit-user-select: none !important;
    }
    .tg-marquee-box {
      position: fixed; pointer-events: none; z-index: 9990;
      background: rgba(56, 189, 248, 0.22); border: 1.5px solid #38bdf8;
      box-shadow: 0 0 0 1px rgba(14, 165, 233, 0.35); border-radius: 4px;
    }
    /* v4.37.0 Telegram Desktop TopBarWidget Selection Action Bar (ported from history_view_top_bar_widget.cpp) */
    #tsb-tg-sel-bar {
      display: none; align-items: center; gap: 10px; flex: 1; min-width: 0;
    }
    #tsb-tg-chat-hdr.tsb-sel-active .tsb-hdr-left,
    #tsb-tg-chat-hdr.tsb-sel-active #tsb-tg-hdr-right {
      display: none !important;
    }
    #tsb-tg-chat-hdr.tsb-sel-active #tsb-tg-sel-bar {
      display: flex !important;
    }
    .tsb-sel-act-btn {
      display: inline-flex; align-items: center; gap: 7px;
      padding: 6px 14px; border-radius: 6px; border: none;
      font-size: 12.5px; font-weight: 800; letter-spacing: 0.4px;
      cursor: pointer; text-transform: uppercase;
      transition: transform 0.1s ease, filter 0.14s ease;
    }
    .tsb-sel-act-btn:hover { filter: brightness(1.12); transform: translateY(-1px); }
    .tsb-sel-act-btn:active { transform: translateY(0); }
    .tsb-sel-act-btn.forward { background: #22c55e; color: #052e16; }
    .tsb-sel-act-btn.delete  { background: #e11d48; color: #ffffff; }
    .tsb-sel-cancel-btn {
      margin-left: auto; background: transparent; border: 1px solid rgba(148,163,184,0.35);
      color: #cbd5e1; padding: 6px 14px; border-radius: 6px; font-size: 12px;
      font-weight: 700; letter-spacing: 0.5px; text-transform: uppercase; cursor: pointer;
    }
    .tsb-sel-cancel-btn:hover { background: rgba(255,255,255,0.08); color: #fff; }
    /* Telegram Desktop right-side selection checkmark circle */
    .tg-sel-check {
      position: absolute; right: -34px; top: 50%; transform: translateY(-50%);
      width: 22px; height: 22px; border-radius: 50%;
      border: 2px solid rgba(148,163,184,0.55); background: rgba(10,18,36,0.85);
      color: transparent; font-size: 12px; font-weight: 900;
      display: none; align-items: center; justify-content: center;
      pointer-events: none; z-index: 9;
    }
    #channel-items.tsb-has-selection .tg-sel-check { display: inline-flex; }
    .tg-msg-row.selected .tg-sel-check {
      display: inline-flex; background: #22c55e; border-color: #22c55e; color: #052e16;
      box-shadow: 0 0 0 2px rgba(34,197,94,0.3);
    }
    /* v4.37.0 Grouped Telegram Album visual container (media_album_id != 0) */
    .tg-album-group {
      grid-column: 1 / -1;
      display: flex; flex-direction: column; gap: 4px;
      padding: 8px 10px 6px; margin-bottom: 10px;
      border-radius: 14px;
      background: rgba(16, 37, 70, 0.45);
      border: 1px solid rgba(56, 189, 248, 0.32);
      border-left: 3px solid #38bdf8;
    }
    .tg-album-group-hdr {
      display: flex; align-items: center; justify-content: space-between;
      font-size: 11px; font-weight: 700; color: #7dd3fc;
      padding: 0 4px 4px; letter-spacing: 0.3px;
    }
    .tg-album-group .tg-msg-row {
      margin-bottom: 4px !important;
    }
    .tg-album-group .tg-msg-row:last-child {
      margin-bottom: 0 !important;
    }

    /* Sticky Date / Type Group Header */
    .tg-date-sep {
      grid-column: 1 / -1;
      display: flex; justify-content: center; margin: 10px 0 8px; position: sticky; top: 4px; z-index: 4;
      pointer-events: none;
    }
    .tg-date-sep span {
      background: rgba(15, 25, 48, 0.92); color: #9bb4d8; border: 1px solid rgba(100, 181, 246, 0.24);
      font-size: 11.5px; font-weight: 600; padding: 3px 12px; border-radius: 999px;
      backdrop-filter: blur(6px);
    }

    /* Base Card / Row (Details + Thumbnails default) */
    .tg-msg-row {
      display: flex; align-items: center; gap: 12px; padding: 9px 14px; margin-bottom: 8px;
      background: #102546; border: 1px solid rgba(99, 145, 214, 0.22); border-radius: 12px;
      cursor: pointer; position: relative; transition: background 0.12s ease, border-color 0.12s ease;
    }
    .tg-msg-row:hover { background: #142f59; border-color: rgba(233, 69, 96, 0.48); }
    .tg-msg-row.selected { background: #19386b; border-color: #e94560; box-shadow: 0 0 0 1px rgba(233,69,96,0.42); }
    .tg-msg-row.focused { outline: 2px solid #64b5f6; outline-offset: -1px; }

    .tg-order-badge {
      position: absolute; top: 5px; left: 5px; z-index: 8;
      min-width: 20px; height: 20px; padding: 0 5px; border-radius: 999px;
      background: #e94560; color: #fff; font-size: 10.5px; font-weight: 800;
      display: none; align-items: center; justify-content: center;
      box-shadow: 0 2px 6px rgba(0,0,0,0.55);
    }
    .tg-msg-row.selected.multi .tg-order-badge { display: inline-flex; }

    /* Uniform 16:9 Thumbnail + Working Clickable Play Icon */
    .tg-thumb-wrap {
      position: relative; width: 112px; height: 63px; min-width: 112px; border-radius: 8px;
      overflow: hidden; background: #070c18; flex-shrink: 0;
      border: 1px solid rgba(255,255,255,0.1);
    }
    .tg-thumb-img {
      width: 100% !important; height: 100% !important; object-fit: cover !important;
      object-position: center !important; display: block !important;
    }
    .tg-thumb-fallback {
      width: 100%; height: 100%; display: flex; align-items: center; justify-content: center;
      font-size: 22px; color: #6483b2; background: linear-gradient(135deg, #0b152a, #132544);
    }
    .tg-play-ov {
      position: absolute; inset: 0; display: flex; align-items: center; justify-content: center;
      background: rgba(0,0,0,0.28); opacity: 0.92; transition: background 0.15s, opacity 0.15s;
      cursor: pointer; z-index: 3; border: none; padding: 0; width: 100%; height: 100%;
    }
    .tg-play-ov:hover { background: rgba(0,0,0,0.46); opacity: 1; }
    .tg-play-circle {
      width: 32px; height: 32px; border-radius: 50%; background: rgba(233, 69, 96, 0.92);
      color: #fff; display: flex; align-items: center; justify-content: center;
      padding-left: 2px; box-shadow: 0 2px 10px rgba(0,0,0,0.55);
      transition: transform 0.14s ease, background 0.14s ease;
    }
    .tg-play-ov:hover .tg-play-circle { transform: scale(1.12); background: #ff4d6d; }
    .tg-dur-badge {
      position: absolute; right: 4px; bottom: 4px; z-index: 4; pointer-events: none;
      background: rgba(0,0,0,0.8); color: #f8fafc; font-size: 10px; font-weight: 600;
      padding: 1px 5px; border-radius: 4px;
    }

    .tg-msg-body { flex: 1; min-width: 0; display: flex; flex-direction: column; gap: 4px; }
    .tg-msg-head { display: flex; align-items: center; gap: 7px; flex-wrap: wrap; }
    .tg-sender { font-size: 12px; font-weight: 700; color: #64b5f6; }
    .tg-mid { font-size: 11px; color: #6f89b0; font-family: ui-monospace, Consolas, monospace; }
    .tg-media-pills { display: inline-flex; gap: 5px; flex-wrap: wrap; }
    .tg-pill {
      font-size: 10.5px; font-weight: 600; padding: 1px 6px; border-radius: 4px;
      background: rgba(100, 181, 246, 0.14); color: #9bd0ff;
    }
    .tg-reply-quote {
      border-left: 3px solid #ff4d6d; padding: 4px 9px; margin: 2px 0 6px 0;
      background: rgba(255, 77, 109, 0.11); border-radius: 0 6px 6px 0;
      font-size: 11.5px; color: #dce8ff; cursor: pointer;
      display: flex; flex-direction: column; gap: 1px; max-width: 100%; overflow: hidden;
      transition: background 0.12s ease;
    }
    .tg-reply-quote:hover { background: rgba(255, 77, 109, 0.19); }
    .tg-reply-quote-author {
      font-weight: 700; font-size: 11.5px; color: #ff7a92;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tg-reply-quote-text {
      font-size: 11.5px; color: #c7d7f2;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tg-caption {
      font-size: 13.5px; color: #eef4ff; line-height: 1.38; word-break: break-word; white-space: pre-wrap;
    }
    .tg-hashtag, .tg-mention, .tg-link {
      color: #64b5f6; text-decoration: none; cursor: pointer; font-weight: 500;
    }
    .tg-hashtag:hover, .tg-mention:hover, .tg-link:hover { text-decoration: underline; color: #90caf9; }
    .tg-code {
      background: rgba(0,0,0,0.35); padding: 1px 5px; border-radius: 4px;
      font-family: ui-monospace, Consolas, monospace; font-size: 12px; color: #ffd180;
    }

    /* Right-Aligned Always-Visible Go TSB Action Buttons + Meta Column */
    .tg-right-col {
      display: flex; flex-direction: column; align-items: flex-end; justify-content: center;
      gap: 6px; flex-shrink: 0; margin-left: auto;
    }
    .tg-actions {
      display: inline-flex; align-items: center; gap: 5px; flex-wrap: nowrap;
      opacity: 1 !important; /* ALWAYS visible by default, no hover needed */
    }
    .tg-act-btn {
      background: #173361; color: #e2eeff; border: 1px solid rgba(100,181,246,0.28);
      border-radius: 999px; padding: 3px 10px; font-size: 11px; font-weight: 600; cursor: pointer;
      transition: background 0.12s, border-color 0.12s, transform 0.1s; white-space: nowrap;
    }
    .tg-act-btn:hover { background: #224a8a; border-color: #64b5f6; color: #fff; transform: translateY(-1px); }
    .tg-act-btn.dl { background: #e94560; border-color: #e94560; color: #fff; }
    .tg-act-btn.dl:hover { background: #ff5673; }
    .tg-act-btn.del { background: #dc2626; border-color: #ef4444; color: #fff; }
    .tg-act-btn.del:hover { background: #ef4444; }
    .tg-meta-right {
      display: inline-flex; align-items: center; gap: 8px; font-size: 11px; color: #87a1c7; white-space: nowrap;
    }

    /* ===================================================================== */
    /* 7 Explorer / Directory Opus Item View Layouts                         */
    /* ===================================================================== */
    #channel-items.view-large-icons {
      display: grid !important; grid-template-columns: repeat(auto-fill, minmax(210px, 1fr)) !important;
      gap: 12px !important; align-content: start !important;
    }
    #channel-items.view-large-icons .tg-msg-row {
      flex-direction: column; align-items: stretch; padding: 10px; margin-bottom: 0; gap: 8px;
    }
    #channel-items.view-large-icons .tg-thumb-wrap { width: 100%; height: 118px; min-width: 0; }
    #channel-items.view-large-icons .tg-right-col { align-items: stretch; width: 100%; }
    #channel-items.view-large-icons .tg-actions { flex-wrap: wrap; justify-content: flex-start; }

    #channel-items.view-small-icons {
      display: grid !important; grid-template-columns: repeat(auto-fill, minmax(150px, 1fr)) !important;
      gap: 10px !important; align-content: start !important;
    }
    #channel-items.view-small-icons .tg-msg-row {
      flex-direction: column; align-items: stretch; padding: 8px; margin-bottom: 0; gap: 6px;
    }
    #channel-items.view-small-icons .tg-thumb-wrap { width: 100%; height: 82px; min-width: 0; }
    #channel-items.view-small-icons .tg-msg-head,
    #channel-items.view-small-icons .tg-reply-quote { display: none; }
    #channel-items.view-small-icons .tg-caption {
      font-size: 12px; display: -webkit-box; -webkit-line-clamp: 2; -webkit-box-orient: vertical; overflow: hidden;
    }
    #channel-items.view-small-icons .tg-right-col { align-items: stretch; width: 100%; }
    #channel-items.view-small-icons .tg-actions { flex-wrap: wrap; gap: 3px; }
    #channel-items.view-small-icons .tg-act-btn { padding: 2px 6px; font-size: 10px; }

    #channel-items.view-thumbnails {
      display: grid !important; grid-template-columns: repeat(auto-fill, minmax(192px, 1fr)) !important;
      gap: 12px !important; align-content: start !important;
    }
    #channel-items.view-thumbnails .tg-msg-row {
      flex-direction: column; align-items: stretch; padding: 8px; margin-bottom: 0; gap: 6px;
    }
    #channel-items.view-thumbnails .tg-thumb-wrap { width: 100%; height: 108px; min-width: 0; }
    #channel-items.view-thumbnails .tg-msg-head,
    #channel-items.view-thumbnails .tg-reply-quote { display: none; }
    #channel-items.view-thumbnails .tg-caption {
      font-size: 12px; display: -webkit-box; -webkit-line-clamp: 2; -webkit-box-orient: vertical; overflow: hidden;
    }
    #channel-items.view-thumbnails .tg-right-col { align-items: stretch; width: 100%; }
    #channel-items.view-thumbnails .tg-actions { flex-wrap: wrap; gap: 4px; }
    #channel-items.view-thumbnails .tg-act-btn { padding: 2px 7px; font-size: 10px; }

    #channel-items.view-tiles {
      display: grid !important; grid-template-columns: repeat(auto-fill, minmax(360px, 1fr)) !important;
      gap: 10px !important; align-content: start !important;
    }
    #channel-items.view-tiles .tg-msg-row { margin-bottom: 0; padding: 9px 11px; flex-wrap: wrap; }
    #channel-items.view-tiles .tg-thumb-wrap { width: 88px; height: 50px; min-width: 88px; }
    #channel-items.view-tiles .tg-right-col { width: 100%; flex-direction: row; align-items: center; justify-content: space-between; margin-left: 0; }

    #channel-items.view-list .tg-msg-row {
      padding: 5px 10px; margin-bottom: 4px; border-radius: 8px; gap: 10px;
    }
    #channel-items.view-list .tg-thumb-wrap { width: 42px; height: 26px; min-width: 42px; border-radius: 5px; }
    #channel-items.view-list .tg-play-circle { width: 18px; height: 18px; }
    #channel-items.view-list .tg-play-circle svg { width: 9px; height: 9px; }
    #channel-items.view-list .tg-dur-badge,
    #channel-items.view-list .tg-msg-head,
    #channel-items.view-list .tg-reply-quote { display: none; }
    #channel-items.view-list .tg-caption { font-size: 12.5px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
    #channel-items.view-list .tg-right-col { flex-direction: row; align-items: center; gap: 8px; }

    #channel-items.view-details .tg-details-hdr {
      display: grid; grid-template-columns: 1fr 78px 78px 110px 285px; gap: 10px;
      padding: 7px 12px; margin-bottom: 6px; border-radius: 8px;
      background: #0b1831; border: 1px solid rgba(100,181,246,0.22);
      font-size: 11px; font-weight: 700; color: #8cb2e8; text-transform: uppercase; letter-spacing: 0.4px;
      position: sticky; top: 0; z-index: 6;
    }
    #channel-items.view-details .tg-msg-row {
      display: grid; grid-template-columns: 1fr 78px 78px 110px 285px; gap: 10px;
      align-items: center; padding: 6px 12px; margin-bottom: 4px; border-radius: 8px;
    }
    #channel-items.view-details .tg-thumb-wrap { display: none; }
    #channel-items.view-details .tg-act-btn { padding: 2.5px 6.5px !important; font-size: 10.5px !important; }
    .view-details .tg-actions { gap: 3px !important; }
    .view-details .tg-det-cell { overflow: hidden; text-overflow: ellipsis; white-space: nowrap;  font-size: 12px; color: #b8cde8; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }

    /* ===================================================================== */
    /* View ▾ Dropdown Menu (Exact Image 5 Style)                            */
    /* ===================================================================== */
    .tsb-view-wrap { position: relative; display: inline-flex; flex-shrink: 0; }
    #tsb-view-btn {
      background: #13315c; color: #eef4ff; border: 1px solid rgba(100,181,246,0.3);
      border-radius: 8px; padding: 7px 12px; font-size: 13px; font-weight: 600;
      cursor: pointer; display: inline-flex; align-items: center; gap: 6px;
      transition: background 0.14s, border-color 0.14s; white-space: nowrap;
    }
    #tsb-view-btn:hover { background: #1a4078; border-color: #64b5f6; }
    #tsb-view-menu {
      position: absolute; top: calc(100% + 6px); right: 0; left: auto; z-index: 9990;
      min-width: 224px; background: #1b2234; color: #eef4ff;
      border: 1px solid rgba(120, 155, 215, 0.3); border-radius: 10px;
      box-shadow: 0 16px 40px rgba(0,0,0,0.62); padding: 6px 0; display: none;
    }
    #tsb-view-menu.open { display: block; }
    .tsb-vm-item {
      display: flex; align-items: center; gap: 10px; padding: 7px 14px;
      font-size: 13px; color: #e2e8f0; cursor: pointer; position: relative;
      transition: background 0.1s;
    }
    .tsb-vm-item:hover { background: rgba(100, 181, 246, 0.16); color: #fff; }
    .tsb-vm-item.active { background: rgba(59, 130, 246, 0.22); color: #fff; font-weight: 600; }
    .tsb-vm-icon {
      width: 22px; height: 22px; border-radius: 5px; display: inline-flex;
      align-items: center; justify-content: center; position: relative; flex-shrink: 0;
      background: rgba(255,255,255,0.06);
    }
    .tsb-vm-item.active .tsb-vm-icon { background: #1d4ed8; }
    .tsb-vm-chk {
      position: absolute; right: -4px; bottom: -4px; width: 13px; height: 13px;
      border-radius: 50%; background: #10b981; color: #fff; display: none;
      align-items: center; justify-content: center;
    }
    .tsb-vm-item.active .tsb-vm-chk { display: inline-flex; }
    .tsb-vm-sep { height: 1px; background: rgba(255,255,255,0.1); margin: 5px 10px; }
    .tsb-vm-arrow { margin-left: auto; font-size: 10px; color: #94a3b8; }
    .tsb-vm-sub {
      position: absolute; top: -4px; right: calc(100% + 4px); left: auto; min-width: 190px;
      background: #1b2234; border: 1px solid rgba(120, 155, 215, 0.3); border-radius: 10px;
      box-shadow: 0 14px 36px rgba(0,0,0,0.62); padding: 6px 0; display: none; z-index: 9995;
    }
    .tsb-vm-item:hover > .tsb-vm-sub, .tsb-vm-item.sub-open > .tsb-vm-sub { display: block; }

    /* Toolbar Inline + Upload Queue HUD + Popup */
    .tsb-toolbar-inline {
      display: flex !important; align-items: center !important; flex-wrap: wrap !important;
      gap: 5px !important; width: 100% !important; max-width: 100% !important; box-sizing: border-box !important;
    }
    .tsb-toolbar-inline button {
      white-space: nowrap !important; flex-shrink: 0 !important;
      padding: 6px 10px !important; font-size: 12.5px !important;
    }
    .tsb-toolbar-inline > div { flex-shrink: 0 !important; }
    .tsb-btn-live-on { background: #e94560 !important; color: #fff !important; opacity: 1 !important; border-color: #e94560 !important; }
    .tsb-btn-pl-on   { background: #1d4ed8 !important; color: #fff !important; opacity: 1 !important; border-color: #3b82f6 !important; }
    .tsb-btn-play-on { background: #10b981 !important; color: #fff !important; opacity: 1 !important; border-color: #10b981 !important; }

    #tsb-upload-hud {
      margin-left: auto; min-width: 192px; max-width: 224px; box-sizing: border-box; flex: 0 1 240px;
      background: #0e1d3b; border: 1px solid rgba(233, 69, 96, 0.5);
      border-radius: 9px; padding: 4px 10px; cursor: pointer;
      display: flex; flex-direction: column; gap: 2px;
      transition: background 0.15s, border-color 0.15s, transform 0.12s;
      box-shadow: 0 2px 10px rgba(0, 0, 0, 0.25);
    }
    #tsb-upload-hud:hover { background: #152952; border-color: #e94560; transform: translateY(-1px); }
    .tsb-up-top { display: flex; align-items: center; justify-content: space-between; gap: 6px; }
    .tsb-up-title { font-size: 11.5px; font-weight: 700; color: #f1f5f9; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; max-width: 138px; }
    .tsb-up-stats { display: inline-flex; align-items: center; gap: 4px; flex-shrink: 0; }
    .tsb-up-count { font-size: 10px; font-weight: 700; padding: 1px 6px; border-radius: 999px; background: rgba(233, 69, 96, 0.22); color: #ff7a92; white-space: nowrap; }
    .tsb-up-count.idle { background: rgba(100, 181, 246, 0.14); color: #93c5fd; }
    .tsb-up-stat-ok { font-size: 10px; font-weight: 700; padding: 1px 5px; border-radius: 999px; background: rgba(16, 185, 129, 0.2); color: #6ee7b7; white-space: nowrap; }
    .tsb-up-stat-fail { font-size: 10px; font-weight: 700; padding: 1px 5px; border-radius: 999px; background: rgba(239, 68, 68, 0.22); color: #fca5a5; white-space: nowrap; }
    .tsb-up-cap { font-size: 10.5px; color: #9ab3d6; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
    .tsb-up-bar-wrap { width: 100%; height: 4px; border-radius: 999px; background: rgba(255,255,255,0.1); overflow: hidden; }
    .tsb-up-bar-fill { height: 100%; width: 0%; background: linear-gradient(90deg, #e94560, #ff758f); border-radius: 999px; transition: width 0.2s ease; }
    .tsb-up-bar-fill.uploaded  { background: linear-gradient(90deg, #0ea5e9, #22d3ee) !important; }
    .tsb-up-bar-fill.completed { background: linear-gradient(90deg, #10b981, #34d399) !important; }
    .tsb-up-bar-fill.failed, .tsb-up-bar-fill.cancelled { background: linear-gradient(90deg, #ef4444, #f87171) !important; }

    #tsb-upload-popup-bg {
      position: fixed; inset: 0; background: rgba(8, 12, 24, 0.68); backdrop-filter: blur(4px);
      display: none; align-items: center; justify-content: center; z-index: 99990; padding: 16px;
    }
    #tsb-upload-popup-bg.open { display: flex; }
    #tsb-upload-popup {
      width: 100%; max-width: 650px; max-height: 80vh; background: #121c36; color: #eef4ff;
      border: 1px solid rgba(233, 69, 96, 0.45); border-radius: 14px;
      box-shadow: 0 24px 64px rgba(0,0,0,0.65); display: flex; flex-direction: column; overflow: hidden;
    }
    .tsb-uq-hdr { display: flex; align-items: center; justify-content: space-between; gap: 12px; padding: 14px 18px; background: #0d152a; border-bottom: 1px solid rgba(255,255,255,0.08); flex-wrap: nowrap; }
    .tsb-uq-hdr h3 { margin: 0; font-size: 15px; font-weight: 700; display: flex; align-items: center; gap: 7px; flex-wrap: nowrap; min-width: 0; white-space: nowrap; }
    .tsb-uq-hdr-actions { display: flex; align-items: center; gap: 8px; flex-shrink: 0; white-space: nowrap; }
    .tsb-uq-speed-bar { display: none; align-items: center; justify-content: space-between; gap: 10px; padding: 8px 18px; background: rgba(13, 21, 42, 0.85); border-bottom: 1px solid rgba(100, 181, 246, 0.16); }
    .tsb-uq-speed-bar.active { display: flex; }
    .tsb-uq-clear { background: #1c2c52; color: #cbd5e1; border: 1px solid #2e4273; border-radius: 6px; padding: 4px 10px; font-size: 12px; font-weight: 600; cursor: pointer; }
    .tsb-uq-clear:hover { background: #263b6d; color: #fff; }
    .tsb-uq-clear-all { background: rgba(225, 29, 72, 0.18); color: #fda4af; border: 1px solid rgba(225, 29, 72, 0.55); border-radius: 6px; padding: 4px 10px; font-size: 12px; font-weight: 700; cursor: pointer; transition: background 0.14s, color 0.14s; }
    .tsb-uq-clear-all:hover { background: #e11d48; border-color: #e11d48; color: #fff; }
    .tsb-uq-list { flex: 1 1 auto; min-height: 0; padding: 14px 18px; overflow-y: auto; display: flex; flex-direction: column; gap: 10px; scrollbar-width: thin; scrollbar-color: #334e80 #0d152a; }
    .tsb-uq-empty { text-align: center; color: #8ea6cb; padding: 28px 12px; font-size: 13px; }
    .tsb-uq-item { background: #0e172f; border: 1px solid rgba(100, 181, 246, 0.22); border-radius: 10px; padding: 10px 12px; display: flex; align-items: center; gap: 12px; }
    .tsb-uq-thumb { position: relative; width: 72px; height: 42px; min-width: 72px; border-radius: 7px; overflow: hidden; background: #081022; border: 1px solid rgba(255,255,255,0.1); display: flex; align-items: center; justify-content: center; font-size: 18px; color: #7191bf; flex-shrink: 0; }
    .tsb-uq-thumb img { width: 100%; height: 100%; object-fit: cover; display: block; }
    .tsb-uq-thumb-ov { position: absolute; inset: 0; display: flex; align-items: center; justify-content: center; color: #fff; }
    .tsb-uq-thumb-ov.ok   { background: rgba(16, 185, 129, 0.72); }
    .tsb-uq-thumb-ov.fail { background: rgba(239, 68, 68, 0.76); }
    .tsb-uq-thumb-ov span { width: 26px; height: 26px; border-radius: 50%; display: flex; align-items: center; justify-content: center; background: rgba(0,0,0,0.35); border: 2px solid #fff; font-size: 14px; font-weight: 900; line-height: 1; }
    .tsb-uq-content { flex: 1; min-width: 0; display: flex; flex-direction: column; gap: 5px; }
    .tsb-uq-item-top { display: flex; align-items: flex-start; justify-content: space-between; gap: 10px; }
    .tsb-uq-seq { font-size: 11px; font-weight: 700; color: #64b5f6; margin-right: 5px; font-family: ui-monospace, Consolas, monospace; }
    .tsb-uq-caption { font-size: 13px; font-weight: 600; color: #f8fafc; word-break: break-word; }
    .tsb-uq-fname { font-size: 11.5px; color: #93aed4; word-break: break-all; }
    .tsb-uq-cancel { background: rgba(239, 68, 68, 0.16); color: #fca5a5; border: 1px solid rgba(239, 68, 68, 0.4); border-radius: 50%; width: 26px; height: 26px; cursor: pointer; flex-shrink: 0; display: inline-flex; align-items: center; justify-content: center; padding: 0; }
    .tsb-uq-cancel:hover { background: #ef4444; color: #fff; }
    .tsb-uq-cancel svg, .tsb-uq-cancel path { pointer-events: none; }
    /* v4.25.0 1:1 Telegram RichMessage & PageBlock Table */
    .tg-rich-wrap { display: flex; flex-direction: column; gap: 8px; width: 100%; }
    .tg-rich-table-wrap { width: 100%; overflow-x: auto; border-radius: 8px; }
    .tg-rich-table-cap { text-align: center; font-weight: 700; font-size: 14px; color: #f8fafc; padding: 6px 8px 8px; letter-spacing: 0.01em; }
    .tg-rich-table { width: 100%; border-collapse: collapse; font-size: 13px; color: #e2e8f0; background: rgba(11, 18, 36, 0.55); }
    .tg-rich-table.is-bordered th, .tg-rich-table.is-bordered td { border: 1px solid rgba(148, 163, 184, 0.24); }
    .tg-rich-table th, .tg-rich-table td { padding: 7px 10px; vertical-align: middle; line-height: 1.42; border-bottom: 1px solid rgba(148, 163, 184, 0.16); }
    .tg-rich-table.is-compact th, .tg-rich-table.is-compact td { padding: 4px 7px; font-size: 12.2px; }
    .tg-rich-table { word-break: normal; overflow-wrap: break-word; }
    .tg-rich-table th { font-weight: 700; color: #f8fafc; background: rgba(30, 41, 59, 0.72); white-space: nowrap; }
    .tg-rich-table .tg-hashtag { white-space: nowrap; }
    .tg-rich-table.is-striped tbody tr:nth-child(even) { background: rgba(255, 255, 255, 0.03); }
    .tg-rich-table tbody tr:hover { background: rgba(56, 189, 248, 0.08); }
    .tg-rich-h1 { font-size: 16px; font-weight: 800; color: #f8fafc; margin: 2px 0; }
    .tg-rich-h2 { font-size: 14.5px; font-weight: 700; color: #e2e8f0; margin: 2px 0; }
    .tg-rich-p { font-size: 13.5px; line-height: 1.48; color: #e2e8f0; }
    .tg-rich-divider { border: 0; border-top: 1px solid rgba(148, 163, 184, 0.22); margin: 6px 0; }
    .tg-rich-list { margin: 2px 0; padding-left: 18px; display: flex; flex-direction: column; gap: 3px; }
    .tg-rich-details { background: rgba(15, 23, 42, 0.55); border: 1px solid rgba(148, 163, 184, 0.18); border-radius: 8px; padding: 6px 10px; }
    .tg-rich-details summary { cursor: pointer; font-weight: 600; color: #93c5fd; }
    .tg-marked { background: rgba(250, 204, 21, 0.25); color: #fef08a; padding: 0 3px; border-radius: 3px; }
    .tg-pin-table-ico { display: inline-block; margin-left: 5px; font-size: 12px; opacity: 0.85; vertical-align: baseline; }
    /* v4.26.0 1:1 Telegram Formatting & Tables inside Special Messages Sidebar */
    .tsb-spec-body { overflow-x: auto; overflow-y: auto; max-height: 260px; padding-top: 4px; }
    .tsb-spec-body .tg-rich-table-wrap { max-width: 100%; overflow-x: auto; }
    .tsb-spec-body .tg-rich-table-cap { font-size: 12.5px; padding: 3px 4px 5px; }
    .tsb-spec-body .tg-rich-table { font-size: 11.2px; }
    .tsb-spec-body .tg-rich-table th, .tsb-spec-body .tg-rich-table td { padding: 4px 6px; }
    .tsb-spec-body .tg-code { font-size: 11px; padding: 1px 4px; }
    .tsb-spec-body .tg-spoiler { transition: filter 0.2s ease, background 0.2s ease; cursor: pointer; }


    /* v4.25.0 1:1 Telegram Box 8 Search Results Mode (Images 4-7) */
    #tsb-box8-search-panel { display: none; flex: 1 1 auto; min-height: 0; flex-direction: column; overflow: hidden; background: #0b1326; }
    #tsb-box8-search-panel.active { display: flex; }
    .tsb-srch-subhdr { padding: 6px 10px 4px; font-size: 11px; color: #7c93b8; font-weight: 600; }
    .tsb-srch-scope-bar { display: flex; align-items: center; gap: 8px; padding: 5px 10px 8px; border-bottom: 1px solid rgba(255,255,255,0.07); }
    .tsb-srch-scope-av { width: 22px; height: 22px; border-radius: 50%; object-fit: cover; flex-shrink: 0; background: #1e293b; display: flex; align-items: center; justify-content: center; font-size: 10px; font-weight: 700; color: #fff; overflow: hidden; }
    .tsb-srch-scope-av img { width: 100%; height: 100%; object-fit: cover; }
    #tsb-box8-search-scope { flex: 1; min-width: 0; background: transparent; color: #e2e8f0; border: none; font-size: 13px; font-weight: 600; outline: none; cursor: pointer; }
    #tsb-box8-search-scope option { background: #0f172a; color: #e2e8f0; }
    #tsb-box8-search-close { background: transparent; border: none; color: #94a3b8; font-size: 15px; width: 26px; height: 26px; border-radius: 50%; cursor: pointer; display: inline-flex; align-items: center; justify-content: center; flex-shrink: 0; }
    #tsb-box8-search-close:hover { background: rgba(255,255,255,0.08); color: #fff; }
    #tsb-box8-search-count { padding: 6px 12px; font-size: 11.5px; color: #7c93b8; font-weight: 600; background: rgba(15, 23, 42, 0.55); border-bottom: 1px solid rgba(255,255,255,0.05); }
    #tsb-box8-search-results { flex: 1 1 auto; min-height: 0; overflow-y: auto; overflow-x: hidden; }
    .tsb-srch-empty { display: flex; flex-direction: column; align-items: center; justify-content: center; height: 100%; min-height: 220px; gap: 12px; color: #64748b; font-size: 13px; text-align: center; padding: 20px; }
    .tsb-srch-row { display: flex; align-items: center; gap: 10px; padding: 8px 10px; cursor: pointer; border-bottom: 1px solid rgba(255,255,255,0.04); transition: background 0.12s; }
    .tsb-srch-row:hover { background: rgba(255,255,255,0.06); }
    .tsb-srch-row.active { background: rgba(225, 29, 72, 0.18); }
    .tsb-srch-row-av { position: relative; width: 38px; height: 38px; border-radius: 50%; flex-shrink: 0; background: #1e293b; overflow: hidden; display: flex; align-items: center; justify-content: center; font-size: 12px; font-weight: 700; color: #fff; }
    .tsb-srch-row-av img { width: 100%; height: 100%; object-fit: cover; }
    .tsb-srch-row-body { flex: 1; min-width: 0; }
    .tsb-srch-row-top { display: flex; align-items: center; justify-content: space-between; gap: 6px; }
    .tsb-srch-row-title { font-size: 12.8px; font-weight: 700; color: #f1f5f9; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
    .tsb-srch-row-date { font-size: 11px; color: #7c93b8; flex-shrink: 0; }
    .tsb-srch-row-snip-wrap { display: flex; align-items: center; gap: 7px; margin-top: 3px; min-width: 0; }
    .tsb-srch-row-thumb { width: 28px; height: 28px; border-radius: 5px; object-fit: cover; flex-shrink: 0; border: 1px solid rgba(255,255,255,0.14); background: rgba(15,23,42,0.7); }
    .tsb-srch-row-snip { font-size: 12px; color: #94a3b8; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; flex: 1; min-width: 0; }
    .tsb-srch-hl { color: #38bdf8; font-weight: 700; }

    .tsb-uq-meta { display: flex; align-items: center; justify-content: space-between; font-size: 11.5px; color: #93aed4; }
    .tsb-uq-badge { font-size: 10px; font-weight: 700; padding: 1px 7px; border-radius: 999px; text-transform: uppercase; }
    .tsb-uq-badge.uploading { background: rgba(233,69,96,0.2); color: #ff7a92; }
    .tsb-uq-badge.queued    { background: rgba(245,158,11,0.2); color: #fcd34d; }
    .tsb-uq-badge.uploaded  { background: rgba(14,165,233,0.22); color: #38bdf8; }
    .tsb-uq-badge.completed { background: rgba(16,185,129,0.2); color: #6ee7b7; }
    .tsb-uq-group-hdr { cursor: pointer; user-select: none; }
    .tsb-uq-group-hdr:hover { background: rgba(56, 189, 248, 0.08); }
    .tsb-uq-chevron { display: inline-block; width: 14px; font-size: 12px; color: #7dd3fc; transition: transform 0.16s ease; margin-right: 4px; }
    .tsb-uq-group.collapsed .tsb-uq-chevron { transform: rotate(-90deg); }
    .tsb-uq-group.collapsed .tsb-uq-group-items { display: none !important; }
    .tsb-uq-badge.cancelled, .tsb-uq-badge.failed { background: rgba(239,68,68,0.22); color: #fca5a5; }

    /* =========================================================================
       v4.7.0 Responsive Scaling Fix (1440px, 1280px, 1024px, 960px, compact)
       ========================================================================= */
    html, body { max-width: 100vw !important; overflow-x: hidden !important; }
    .app-shell, .layout, .main-content, .content-area, #view-channel-browser,
    .channel-browser-grid, .channel-layout, .tg-main, .tg-msg-row {
      min-width: 0 !important;
      box-sizing: border-box !important;
    }
    .tg-caption, .tg-caption a, .tg-link {
      overflow-wrap: anywhere !important;
      word-break: break-word !important;
    }
    .tg-date-sep {
      margin: 12px 0 8px !important;
      position: relative !important;
      z-index: 2 !important;
      clear: both !important;
    }
    /* Proportional viewport zoom preserves 100% original desktop layout across all window sizes */

    /* Custom Drag-Sortable Channel Selector + Crisp Aligned Chevron */
    .tsb-chan-wrap {
      position: relative; display: inline-flex; align-items: center;
      min-width: 210px; max-width: 300px;
    }
    #tsb-chan-btn {
      width: 100%; display: inline-flex; align-items: center; justify-content: space-between;
      gap: 10px; padding: 8px 12px; border-radius: 10px;
      background: #0d2b57; border: 1px solid rgba(100, 181, 246, 0.35);
      color: #f1f5f9; font-size: 13.5px; font-weight: 500; cursor: pointer;
      transition: border-color 0.15s, background 0.15s;
    }
    #tsb-chan-btn:hover, #tsb-chan-btn.open { border-color: #f43f72; background: #12366b; }
    #tsb-chan-btn-label { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; text-align: left; flex: 1; }
    .tsb-chan-chev { width: 14px; height: 14px; flex-shrink: 0; color: #cbd5e1; transition: transform 0.15s; display: inline-flex; align-items: center; justify-content: center; }
    #tsb-chan-btn.open .tsb-chan-chev { transform: rotate(180deg); color: #f43f72; }
    #tsb-chan-menu {
      position: absolute; top: calc(100% + 5px); left: 0; min-width: 260px; max-width: 340px;
      max-height: 320px; overflow-y: auto; z-index: 9992;
      background: #141c30; border: 1px solid rgba(120, 155, 215, 0.32); border-radius: 10px;
      box-shadow: 0 16px 38px rgba(0,0,0,0.65); padding: 6px; display: none;
    }
    #tsb-chan-menu.open { display: block; }
    .tsb-chan-opt {
      display: flex; align-items: center; gap: 8px; padding: 7px 10px; border-radius: 7px;
      color: #e2e8f0; font-size: 13px; cursor: pointer; user-select: none;
      transition: background 0.12s;
    }
    .tsb-chan-opt:hover { background: rgba(100, 181, 246, 0.16); }
    .tsb-chan-opt.active { background: rgba(244, 63, 114, 0.22); color: #fff; font-weight: 600; }
    .tsb-chan-opt.dragging { opacity: 0.45; }
    .tsb-chan-opt.drag-over { border-top: 2px solid #38bdf8; }
    .tsb-drag-handle {
      display: inline-flex; align-items: center; justify-content: center;
      width: 18px; height: 18px; color: #64748b; cursor: grab; flex-shrink: 0;
    }
    .tsb-drag-handle:hover { color: #93c5fd; }
    .tsb-drag-handle:active { cursor: grabbing; }
    .tsb-chan-hint {
      font-size: 11px; color: #7c93b8; padding: 4px 10px 6px; border-bottom: 1px solid rgba(255,255,255,0.08);
      margin-bottom: 4px;
    }

    /* Universal Thumbnail Box & Retrying Upload Badges */
    .tg-thumb-wrap img.tg-thumb-img {
      width: 100%; height: 100%; object-fit: cover; display: block;
    }
    .tsb-uq-badge-retry {
      background: rgba(245, 158, 11, 0.2); color: #fbbf24; border: 1px solid rgba(245, 158, 11, 0.45);
      border-radius: 999px; padding: 2px 8px; font-size: 11px; font-weight: 600;
    }
    .tsb-uq-retry-btn {
      background: rgba(56, 189, 248, 0.18); color: #7dd3fc; border: 1px solid rgba(56, 189, 248, 0.4);
      border-radius: 6px; padding: 3px 8px; font-size: 11px; font-weight: 600; cursor: pointer;
    }
    .tsb-uq-retry-btn:hover { background: rgba(56, 189, 248, 0.32); color: #fff; }
    .tsb-uq-actions { display: inline-flex; align-items: center; gap: 6px; flex-shrink: 0; }
    .tsb-uq-dismiss {
      width: 24px; height: 24px; border-radius: 50%; border: 1px solid rgba(148,163,184,0.35);
      background: rgba(148,163,184,0.14); color: #cbd5e1; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center; flex-shrink: 0;
      transition: background 0.14s, color 0.14s, border-color 0.14s;
    }
    .tsb-uq-dismiss:hover { background: rgba(239,68,68,0.28); border-color: #f87171; color: #fff; }
    .tsb-uq-grp-badge {
      display: inline-block; font-size: 10.5px; font-weight: 700; padding: 1px 6px;
      border-radius: 4px; background: rgba(99,102,241,0.24); color: #a5b4fc;
      border: 1px solid rgba(99,102,241,0.4); margin-right: 6px; vertical-align: middle;
    }
    #tsb-sfb-reply-bar {
      display: none; align-items: center; justify-content: space-between; gap: 8px;
      padding: 6px 12px; margin: 0 12px 6px 12px; border-radius: 8px;
      background: rgba(56,189,248,0.12); border-left: 3px solid #38bdf8;
      font-size: 12px; color: #e2e8f0;
    }
    #tsb-sfb-reply-bar.open { display: flex; }
    #tsb-sfb-modal.sfb-drag-over {
      outline: 2px dashed #38bdf8 !important;
      outline-offset: -4px;
      box-shadow: 0 0 0 4px rgba(56,189,248,0.22), 0 18px 42px rgba(0,0,0,0.65) !important;
    }

    /* v4.7.0 Full Settings + Network Interface Chooser */
    .tsb-v47-settings-wrap {
      display: flex; flex-direction: column; gap: 18px; margin-top: 18px;
    }
    .tsb-set-card {
      background: rgba(16, 26, 52, 0.88); border: 1px solid rgba(100, 145, 215, 0.24);
      border-radius: 14px; padding: 18px 20px; color: #e2e8f0;
    }
    .tsb-set-hdr {
      display: flex; align-items: center; justify-content: space-between; flex-wrap: wrap;
      gap: 10px; margin-bottom: 14px; padding-bottom: 10px; border-bottom: 1px solid rgba(255,255,255,0.08);
    }
    .tsb-set-hdr h3 { margin: 0; font-size: 16px; color: #f8fafc; display: flex; align-items: center; gap: 8px; }
    .tsb-set-sub { font-size: 12px; color: #8ea6cb; margin-top: 2px; }
    .tsb-btn-primary {
      background: linear-gradient(135deg, #f43f72, #e11d48); color: #fff; border: none;
      border-radius: 8px; padding: 8px 14px; font-size: 12.5px; font-weight: 600; cursor: pointer;
    }
    .tsb-btn-primary:hover { filter: brightness(1.08); }
    .tsb-btn-sec {
      background: #133466; color: #dbeafe; border: 1px solid rgba(100, 181, 246, 0.35);
      border-radius: 8px; padding: 7px 13px; font-size: 12.5px; font-weight: 600; cursor: pointer;
    }
    .tsb-btn-sec:hover { background: #1a4484; }
    .tsb-net-roles-grid {
      display: grid; grid-template-columns: repeat(auto-fit, minmax(220px, 1fr));
      gap: 12px; margin-bottom: 14px;
    }
    .tsb-net-role-box {
      background: rgba(10, 20, 42, 0.78); border: 1px solid rgba(100, 145, 215, 0.22);
      border-radius: 10px; padding: 10px 12px; display: flex; flex-direction: column; gap: 6px;
    }
    .tsb-net-role-box label {
      font-size: 11.5px; font-weight: 700; text-transform: uppercase; letter-spacing: 0.04em; color: #93c5fd;
    }
    .tsb-net-role-box select, .tsb-set-field input, .tsb-set-field select {
      background: #0d2244; color: #f1f5f9; border: 1px solid rgba(100, 155, 225, 0.3);
      border-radius: 8px; padding: 7px 10px; font-size: 13px; width: 100%; box-sizing: border-box;
    }
    .tsb-net-list { display: flex; flex-direction: column; gap: 8px; }
    .tsb-net-row {
      display: flex; align-items: center; gap: 10px; flex-wrap: wrap;
      background: rgba(13, 28, 58, 0.85); border: 1px solid rgba(100, 145, 215, 0.22);
      border-radius: 10px; padding: 10px 12px; transition: border-color 0.14s, background 0.14s;
    }
    .tsb-net-row:hover { border-color: rgba(56, 189, 248, 0.5); }
    .tsb-net-row.dragging { opacity: 0.45; }
    .tsb-net-row.drag-over { border-top: 2px solid #38bdf8; }
    .tsb-net-rank {
      background: rgba(59, 130, 246, 0.22); color: #93c5fd; font-weight: 700; font-size: 11.5px;
      border-radius: 6px; padding: 2px 7px; min-width: 24px; text-align: center;
    }
    .tsb-net-dot { width: 9px; height: 9px; border-radius: 50%; flex-shrink: 0; }
    .tsb-net-dot.up { background: #10b981; box-shadow: 0 0 8px rgba(16,185,129,0.65); }
    .tsb-net-dot.down { background: #64748b; }
    .tsb-net-info { flex: 1; min-width: 180px; }
    .tsb-net-name { font-weight: 600; color: #f8fafc; font-size: 13.5px; display: flex; align-items: center; gap: 7px; flex-wrap: wrap; }
    .tsb-net-meta { font-size: 11.5px; color: #8ea6cb; margin-top: 2px; }
    .tsb-net-pill {
      font-size: 10.5px; font-weight: 600; padding: 2px 7px; border-radius: 999px;
      background: rgba(148, 163, 184, 0.16); color: #cbd5e1;
    }
    .tsb-net-role-btns { display: flex; align-items: center; gap: 5px; flex-wrap: wrap; }
    .tsb-role-chip {
      background: rgba(30, 58, 110, 0.65); color: #cbd5e1; border: 1px solid rgba(100, 155, 225, 0.25);
      border-radius: 999px; padding: 4px 9px; font-size: 11px; font-weight: 600; cursor: pointer;
    }
    .tsb-role-chip:hover { border-color: #38bdf8; color: #fff; }
    .tsb-role-chip.active-up { background: rgba(244, 63, 114, 0.28); border-color: #f43f72; color: #fda4af; }
    .tsb-role-chip.active-dl { background: rgba(14, 165, 233, 0.28); border-color: #38bdf8; color: #bae6fd; }
    .tsb-role-chip.active-gn { background: rgba(16, 185, 129, 0.25); border-color: #10b981; color: #a7f3d0; }
    .tsb-set-grid {
      display: grid; grid-template-columns: repeat(auto-fit, minmax(220px, 1fr)); gap: 12px;
    }
    .tsb-set-field { display: flex; flex-direction: column; gap: 5px; }
    .tsb-set-field label { font-size: 12px; font-weight: 600; color: #cbd5e1; }
    .tsb-set-check {
      display: flex; align-items: center; gap: 8px; padding: 8px 10px;
      background: rgba(10, 20, 42, 0.65); border: 1px solid rgba(100, 145, 215, 0.2);
      border-radius: 8px; cursor: pointer; font-size: 13px; color: #e2e8f0;
    }
    .tsb-set-toast {
      font-size: 12px; color: #34d399; font-weight: 600; margin-left: 8px;
    }


    /* v4.9.0 Zero White Background on Search Input / Wrapper / Autofill */
    #channel-search, .search-input, .search-tags-wrapper, .channel-search-box {
      background: #0d2b57 !important;
      color: #eef4ff !important;
    }
    #channel-search, .search-input {
      background: transparent !important;
      color: #eef4ff !important;
      caret-color: #f43f72 !important;
      border: none !important;
      outline: none !important;
      box-shadow: none !important;
    }
    #channel-search:-webkit-autofill,
    #channel-search:-webkit-autofill:hover,
    #channel-search:-webkit-autofill:focus,
    .search-input:-webkit-autofill {
      -webkit-box-shadow: 0 0 0 1000px #0d2b57 inset !important;
      -webkit-text-fill-color: #eef4ff !important;
      caret-color: #f43f72 !important;
      transition: background-color 99999s ease-in-out 0s !important;
    }
    /* Hide app.js premature live-typing tags; v4.9.0 renders committed tags ONLY after Search submit */
    #channel-search-tags, .channel-search-tags, .search-tags-wrapper .search-tags { display: none !important; }
    
    /* v4.10.0 Perfect Native Responsive Scaling across Maximized, Restored, and Compact Window States */
    html, body { width: 100%; height: 100%; overflow-x: hidden !important; }
    .tg-msg-row { flex-wrap: wrap !important; }
    .tg-msg-body { min-width: 180px !important; flex: 1 1 200px !important; overflow: hidden; }
    .tg-msg-text, .tg-msg-title, .tg-msg-caption { overflow-wrap: break-word !important; word-break: normal !important; }
    .tg-right-col { flex-shrink: 0; max-width: 100%; }
    .tg-actions { flex-wrap: wrap; justify-content: flex-end; }
    .channel-toolbar, .channel-controls, .channel-header-row { flex-wrap: wrap !important; gap: 8px !important; }
    @media (max-width: 1260px) {
      .sidebar, nav.sidebar { width: 182px !important; min-width: 182px !important; }
      #channel-props-panel, .message-properties-panel, .channel-props-panel { width: 250px !important; min-width: 230px !important; }
      .tg-thumb-wrap { width: 96px !important; min-width: 96px !important; height: 54px !important; }
    }
    @media (max-width: 980px) {
      .sidebar, nav.sidebar { width: 152px !important; min-width: 152px !important; }
      .channel-main-grid, .channel-body-grid, .channel-split, .telegram-channel-body {
        display: flex !important; flex-direction: column !important; gap: 10px !important;
      }
      #channel-props-panel, .message-properties-panel, .channel-props-panel {
        width: 100% !important; min-width: 0 !important; max-height: 240px !important; overflow-y: auto !important;
      }
      .tg-right-col { width: 100% !important; justify-content: flex-start !important; margin-top: 4px; }
      .tg-actions { justify-content: flex-start !important; }
    }

    #tsb-committed-tags { display: inline-flex; align-items: center; gap: 6px; flex-wrap: wrap; margin-right: 6px; }
    #tsb-committed-tags {
      display: inline-flex; align-items: center; gap: 6px; flex-wrap: wrap;
      margin-right: 6px;
    }
    .tsb-ctag {
      display: inline-flex; align-items: center; gap: 6px;
      background: linear-gradient(135deg, #f43f72, #e11d48); color: #fff;
      border-radius: 999px; padding: 3px 8px 3px 11px; font-size: 12px; font-weight: 600;
      white-space: nowrap;
    }
    .tsb-ctag-x {
      width: 17px; height: 17px; border-radius: 50%; border: none; padding: 0;
      background: rgba(255,255,255,0.22); color: #fff; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center;
      transition: background 0.14s, transform 0.14s;
    }
    .tsb-ctag-x:hover { background: rgba(255,255,255,0.38); transform: scale(1.08); }

    /* v4.9.0 Livestream Playlist URL Modal Popup */
    
    /* v4.12.0 Adapter Details Button & Telemetry Modal */
    .tsb-net-details-btn {
      background: rgba(56, 189, 248, 0.16) !important; color: #7dd3fc !important;
      border-color: rgba(56, 189, 248, 0.42) !important;
    }
    .tsb-net-details-btn:hover { background: rgba(56, 189, 248, 0.3) !important; color: #fff !important; }
    #tsb-net-details-modal-bg {
      position: fixed; inset: 0; z-index: 10020; background: rgba(5, 10, 24, 0.76);
      backdrop-filter: blur(6px); display: none; align-items: center; justify-content: center;
    }
    #tsb-net-details-modal-bg.open { display: flex; }
    .tsb-nd-modal {
      width: 640px; max-width: 94vw; max-height: 88vh; overflow-y: auto;
      background: #11192c; color: #eef4ff; border: 1px solid rgba(100, 165, 240, 0.36);
      border-radius: 14px; box-shadow: 0 24px 64px rgba(0,0,0,0.75); padding: 20px 22px;
    }
    .tsb-nd-grid {
      display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 10px; margin-top: 12px;
    }
    .tsb-nd-cell {
      background: rgba(15, 30, 58, 0.85); border: 1px solid rgba(99, 145, 214, 0.22);
      border-radius: 10px; padding: 9px 12px;
    }
    .tsb-nd-k { font-size: 10.5px; text-transform: uppercase; letter-spacing: 0.05em; color: #8ab4f8; margin-bottom: 3px; }
    .tsb-nd-v { font-size: 13px; font-weight: 600; color: #f1f5f9; overflow-wrap: break-word; word-break: normal; }
    .tsb-nd-targets {
      margin-top: 12px; background: #0a1428; border: 1px solid rgba(99, 145, 214, 0.2);
      border-radius: 10px; padding: 10px 12px; font-family: ui-monospace, Consolas, monospace; font-size: 11.5px; color: #93c5fd;
      max-height: 120px; overflow-y: auto;
    }

    /* v4.13.0 TSB-Themed Comments Thread View (Telegram Mechanism + Full TSB Items List Capabilities) */
    .tsb-tg-comments-win {
      position: relative;
      width: 820px; max-width: 95vw; height: 84vh; max-height: 820px;
      background: #0d1629; color: #eef4ff; border: 1px solid rgba(100, 165, 240, 0.32);
      border-radius: 14px; box-shadow: 0 26px 70px rgba(0,0,0,0.82);
      display: flex; flex-direction: column; overflow: hidden;
    }
    .tsb-tgc-hdr {
      display: flex; align-items: center; justify-content: space-between; gap: 12px; padding: 12px 16px;
      background: #14213d; border-bottom: 1px solid rgba(100, 165, 240, 0.22);
    }
    .tsb-tgc-hdr-left { display: flex; align-items: center; gap: 12px; min-width: 0; }
    .tsb-tgc-back {
      width: 34px; height: 34px; border-radius: 10px; border: 1px solid rgba(100, 165, 240, 0.24);
      background: rgba(15, 30, 58, 0.85); color: #b8d0f2; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center;
    }
    .tsb-tgc-back:hover { background: rgba(233, 69, 96, 0.2); border-color: #e94560; color: #fff; }
    .tsb-tgc-title { font-size: 15.5px; font-weight: 700; color: #fff; line-height: 1.2; }
    .tsb-tgc-sub { font-size: 12px; color: #8ab4f8; }
    .tsb-tgc-post {
      margin: 12px 16px 6px 16px; padding: 11px 14px; border-radius: 12px;
      background: #122342; border: 1px solid rgba(99, 145, 214, 0.24); border-left: 3px solid #e94560;
    }
    .tsb-tgc-post-sender { font-size: 12.5px; font-weight: 700; color: #64b5f6; margin-bottom: 4px; }
    .tsb-tgc-post-body { font-size: 13px; color: #e2ecf7; white-space: pre-wrap; word-break: break-word; }
    .tsb-tgc-list {
      flex: 1; overflow-y: auto; padding: 10px 16px 16px 16px; display: flex; flex-direction: column; gap: 10px;
    }
    .tsb-tgc-card {
      background: #10203d; border: 1px solid rgba(99, 145, 214, 0.24); border-radius: 12px;
      padding: 10px 12px; display: flex; align-items: flex-start; gap: 12px;
      transition: background 0.14s ease, border-color 0.14s ease;
    }
    .tsb-tgc-card:hover { background: #152a50; border-color: rgba(233, 69, 96, 0.48); }
    .tsb-tgc-card.me { border-left: 3px solid #e94560; background: #132548; }
    .tsb-tgc-thumb {
      position: relative; width: 92px; height: 56px; border-radius: 8px; overflow: hidden;
      background: #091224; border: 1px solid rgba(99, 145, 214, 0.22); flex-shrink: 0;
      display: flex; align-items: center; justify-content: center; cursor: pointer;
    }
    .tsb-tgc-thumb img { width: 100%; height: 100%; object-fit: cover; display: block; }
    .tsb-tgc-play {
      position: absolute; width: 28px; height: 28px; border-radius: 50%;
      background: rgba(233, 69, 96, 0.92); color: #fff; border: none;
      display: flex; align-items: center; justify-content: center; cursor: pointer;
      box-shadow: 0 3px 10px rgba(0,0,0,0.45);
    }
    .tsb-tgc-play:hover { background: #ff5c77; transform: scale(1.06); }
    .tsb-tgc-body { flex: 1; min-width: 0; }
    .tsb-tgc-top { display: flex; align-items: center; justify-content: space-between; gap: 8px; flex-wrap: wrap; margin-bottom: 4px; }
    .tsb-tgc-meta-row { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; min-width: 0; }
    .tsb-tgc-b-author { font-size: 12.5px; font-weight: 700; color: #64b5f6; }
    .tsb-tgc-pill {
      font-size: 10.5px; font-weight: 600; padding: 1px 6px; border-radius: 5px;
      background: rgba(100, 181, 246, 0.14); color: #93c5fd; border: 1px solid rgba(100, 181, 246, 0.22);
    }
    .tsb-tgc-actions { display: flex; align-items: center; gap: 5px; flex-wrap: wrap; }
    .tsb-tgc-act {
      font-size: 11px; font-weight: 600; padding: 3px 8px; border-radius: 6px; cursor: pointer;
      border: 1px solid rgba(100, 165, 240, 0.28); background: rgba(20, 36, 68, 0.9); color: #dbeafe;
    }
    .tsb-tgc-act:hover { background: rgba(100, 165, 240, 0.22); color: #fff; }
    .tsb-tgc-act.primary { background: #e94560; border-color: #e94560; color: #fff; }
    .tsb-tgc-act.primary:hover { background: #ff5c77; }
    .tsb-tgc-act.danger { background: rgba(220, 38, 38, 0.2); border-color: rgba(239, 68, 68, 0.45); color: #fca5a5; }
    .tsb-tgc-act.danger:hover { background: #dc2626; color: #fff; }
    .tsb-tgc-b-text { font-size: 13.5px; color: #eef4ff; white-space: pre-wrap; word-break: break-word; line-height: 1.42; }
    .tsb-tgc-b-time { font-size: 11px; color: #8ea6cb; margin-top: 4px; text-align: right; }
    .tsb-tgc-empty { text-align: center; color: #8ea6cb; font-size: 13px; padding: 34px 12px; }
    .tsb-tgc-reply-bar {
      display: none; align-items: center; justify-content: space-between; gap: 8px;
      padding: 6px 14px; background: #122342; border-top: 1px solid rgba(100, 165, 240, 0.2);
      font-size: 12px; color: #93c5fd;
    }
    .tsb-tgc-reply-bar.open { display: flex; }
    .tsb-tgc-composer {
      display: flex; align-items: center; gap: 8px; padding: 10px 14px;
      background: #14213d; border-top: 1px solid rgba(100, 165, 240, 0.22);
    }
    .tsb-tgc-attach {
      height: 36px; padding: 0 11px; border-radius: 10px;
      border: 1px solid rgba(100, 165, 240, 0.3); background: rgba(15, 30, 58, 0.9);
      color: #dbeafe; font-size: 12px; font-weight: 600; cursor: pointer;
      display: inline-flex; align-items: center; gap: 5px; flex-shrink: 0;
    }
    .tsb-tgc-attach:hover { border-color: #e94560; background: rgba(233, 69, 96, 0.16); color: #fff; }
    .tsb-tgc-mode-sel {
      height: 36px; border-radius: 10px; padding: 0 8px; font-size: 12px;
      background: #0d1629; color: #dbeafe; border: 1px solid rgba(100, 165, 240, 0.28); outline: none;
    }
    .tsb-tgc-input {
      flex: 1; background: #0d1629; color: #eef4ff; border: 1px solid rgba(100, 165, 240, 0.26);
      border-radius: 10px; padding: 9px 14px; font-size: 13.5px; outline: none;
    }
    .tsb-tgc-input:focus { border-color: #e94560; }
    .tsb-tgc-send {
      height: 36px; padding: 0 16px; border-radius: 10px; border: none; background: #e94560;
      color: #fff; font-size: 13px; font-weight: 700; cursor: pointer;
      display: inline-flex; align-items: center; gap: 6px; flex-shrink: 0;
    }
    .tsb-tgc-send:hover { background: #ff5c77; }
    .tsb-tgc-drop-ov {
      position: absolute; inset: 0; z-index: 20; display: none;
      align-items: center; justify-content: center; flex-direction: column; gap: 8px;
      background: rgba(13, 22, 41, 0.9); border: 2px dashed #e94560; border-radius: 14px;
      color: #fff; font-size: 16px; font-weight: 700; pointer-events: none;
    }
    .tsb-tg-comments-win.drag-active .tsb-tgc-drop-ov { display: flex; }

    /* v4.14.0 Visual Allowed Chats Picker Modal */
    #tsb-chats-picker-bg {
      position: fixed; inset: 0; z-index: 10030; background: rgba(5, 10, 24, 0.78);
      backdrop-filter: blur(6px); display: none; align-items: center; justify-content: center;
    }
    #tsb-chats-picker-bg.open { display: flex; }
    .tsb-cp-win {
      width: 640px; max-width: 94vw; max-height: 84vh; display: flex; flex-direction: column;
      background: #0d1629; color: #eef4ff; border: 1px solid rgba(100, 165, 240, 0.34);
      border-radius: 14px; box-shadow: 0 24px 64px rgba(0,0,0,0.8); overflow: hidden;
    }
    .tsb-cp-hdr {
      display: flex; align-items: center; justify-content: space-between; padding: 14px 18px;
      background: #14213d; border-bottom: 1px solid rgba(100, 165, 240, 0.22);
    }
    .tsb-cp-hdr h3 { margin: 0; font-size: 15.5px; color: #fff; }
    .tsb-cp-bar {
      display: flex; align-items: center; gap: 8px; padding: 10px 16px;
      background: #101c34; border-bottom: 1px solid rgba(100, 165, 240, 0.16);
    }
    .tsb-cp-search {
      flex: 1; background: #091224; color: #eef4ff; border: 1px solid rgba(100, 165, 240, 0.28);
      border-radius: 8px; padding: 7px 11px; font-size: 13px; outline: none;
    }
    .tsb-cp-search:focus { border-color: #e94560; }
    .tsb-cp-list {
      flex: 1; overflow-y: auto; padding: 10px 16px; display: flex; flex-direction: column; gap: 6px;
    }
    .tsb-cp-row {
      display: flex; align-items: center; gap: 10px; padding: 8px 12px; border-radius: 9px;
      background: #10203d; border: 1px solid rgba(99, 145, 214, 0.22); cursor: pointer;
    }
    .tsb-cp-row:hover { background: #152a50; border-color: rgba(233, 69, 96, 0.45); }
    .tsb-cp-row input[type="checkbox"] { width: 16px; height: 16px; accent-color: #e94560; cursor: pointer; }
    .tsb-cp-title { flex: 1; font-size: 13.5px; font-weight: 600; color: #eef4ff; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
    .tsb-cp-id { font-size: 11px; color: #8ea6cb; font-family: ui-monospace, Consolas, monospace; }
    .tsb-cp-kind {
      font-size: 10.5px; font-weight: 700; text-transform: uppercase; padding: 2px 7px; border-radius: 5px;
      background: rgba(100, 181, 246, 0.16); color: #93c5fd; border: 1px solid rgba(100, 181, 246, 0.25);
    }
    .tsb-cp-ftr {
      display: flex; align-items: center; justify-content: space-between; gap: 10px; padding: 12px 16px;
      background: #14213d; border-top: 1px solid rgba(100, 165, 240, 0.22);
    }

    /* v4.12.0 Authentic Telegram Desktop Right-Click Context Menu (matches image_bb9d1b.png) */
    #tsb-tg-ctx-wrap {
      position: fixed; z-index: 10050; display: none; flex-direction: column; gap: 6px;
      user-select: none; pointer-events: auto;
    }
    #tsb-tg-ctx-wrap.open { display: flex; }
    .tsb-ctx-react-bar {
      display: inline-flex; align-items: center; gap: 4px; padding: 5px 9px;
      background: #10121e; border: 1px solid rgba(255,255,255,0.09);
      border-radius: 999px; box-shadow: 0 10px 30px rgba(0,0,0,0.68);
    }
    .tsb-ctx-react-btn {
      width: 32px; height: 32px; border-radius: 50%; border: none; background: transparent;
      font-size: 19px; cursor: pointer; display: inline-flex; align-items: center; justify-content: center;
      transition: transform 0.12s ease, background 0.12s ease;
    }
    .tsb-ctx-react-btn:hover { transform: scale(1.22); background: rgba(255,255,255,0.09); }
    .tsb-ctx-menu {
      min-width: 224px; background: #10121e; border: 1px solid rgba(255,255,255,0.09);
      border-radius: 12px; padding: 6px 0; box-shadow: 0 16px 46px rgba(0,0,0,0.78);
      color: #eef2ff; font-size: 13.5px;
    }
    .tsb-ctx-item {
      display: flex; align-items: center; gap: 14px; padding: 8px 16px; cursor: pointer;
      color: #eef2ff; background: transparent; border: none; width: 100%; text-align: left;
      font-size: 13.5px; font-weight: 500; transition: background 0.1s ease;
    }
    .tsb-ctx-item:hover { background: #1e2336; }
    .tsb-ctx-item.danger { color: #ff6b81; }
    .tsb-ctx-item svg { width: 17px; height: 17px; flex-shrink: 0; opacity: 0.9; }
    .tsb-ctx-sep { height: 1px; background: rgba(255,255,255,0.08); margin: 4px 0; }
    .tsb-ctx-footer {
      padding: 7px 16px 4px 16px; font-size: 11.5px; color: #8c95b0;
      border-top: 1px solid rgba(255,255,255,0.08); margin-top: 4px;
    }

    #tsb-live-modal-bg {
      position: fixed; inset: 0; z-index: 9999; background: rgba(5, 10, 24, 0.72);
      backdrop-filter: blur(5px); display: none; align-items: center; justify-content: center;
    }
    #tsb-live-modal-bg.open { display: flex; }
    .tsb-live-modal {
      width: 540px; max-width: 92vw; background: #141c30; color: #eef4ff;
      border: 1px solid rgba(100, 165, 240, 0.35); border-radius: 14px;
      box-shadow: 0 22px 60px rgba(0,0,0,0.7); padding: 20px 22px;
    }
    .tsb-live-hdr {
      display: flex; align-items: center; justify-content: space-between; margin-bottom: 12px;
    }
    .tsb-live-hdr h3 { margin: 0; font-size: 16px; color: #f8fafc; }
    .tsb-live-close {
      width: 28px; height: 28px; border-radius: 50%; border: none;
      background: rgba(255,255,255,0.1); color: #cbd5e1; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center;
    }
    .tsb-live-close:hover { background: rgba(244,63,114,0.35); color: #fff; }
    .tsb-live-url-row {
      display: flex; gap: 8px; align-items: center; margin: 12px 0;
    }
    .tsb-live-url-input {
      flex: 1; background: #0a1730; color: #7dd3fc; border: 1px solid rgba(100,165,240,0.3);
      border-radius: 8px; padding: 9px 12px; font-family: ui-monospace, Consolas, monospace; font-size: 12.5px;
    }


    /* =====================================================================
       v4.15.0 In-Pane Comments View + Unified Split Dropzone + Telegram Boxes
       ===================================================================== */
    #tsb-comments-inpane {
      display: none; flex-direction: column; position: relative;
      background: #0d1b33; border: 1px solid #1f3358; border-radius: 12px;
      min-height: 540px; height: calc(100vh - 185px); overflow: hidden;
      margin-top: 8px;
    }
    #tsb-comments-inpane.open { display: flex; }
    .tsb-inpane-hdr {
      display: flex; align-items: center; justify-content: space-between; gap: 12px;
      padding: 12px 16px; background: #10203d; border-bottom: 1px solid #1f3358; flex-shrink: 0;
    }
    .tsb-inpane-hdr-left { display: flex; align-items: center; gap: 12px; min-width: 0; }
    .tsb-inpane-back {
      width: 34px; height: 34px; border-radius: 9px; border: 1px solid #2b4570;
      background: #14284c; color: #eef4ff; cursor: pointer; display: inline-flex;
      align-items: center; justify-content: center; flex-shrink: 0; transition: all 0.14s ease;
    }
    .tsb-inpane-back:hover { background: #e94560; border-color: #e94560; color: #fff; }
    .tsb-inpane-title { font-size: 15px; font-weight: 700; color: #eef4ff; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
    .tsb-inpane-sub { font-size: 12px; color: #8ea6cb; }
    .tsb-inpane-post { max-height: 140px; overflow-y: auto;
      padding: 12px 16px; background: #132544; border-bottom: 1px solid #1f3358; flex-shrink: 0;
    }
    .tsb-inpane-feed {
      flex: 1; overflow-y: auto; padding: 14px 16px; display: flex; flex-direction: column; gap: 10px;
      position: relative;
    }
    /* Unified TSB Top/Bottom Split Upload Dropzone (identical to Main Items List) */
    .tsb-split-drop-ov {
      display: none; position: absolute; inset: 8px; z-index: 40;
      flex-direction: column; gap: 10px; pointer-events: none;
    }
    #tsb-comments-inpane.drag-active .tsb-split-drop-ov { display: flex; pointer-events: auto; }
    .tsb-split-zone {
      flex: 1; border-radius: 12px; border: 2px dashed #3b82f6;
      background: rgba(13, 27, 51, 0.92); backdrop-filter: blur(4px);
      display: flex; flex-direction: column; align-items: center; justify-content: center; gap: 6px;
      color: #eef4ff; font-weight: 700; font-size: 15px; transition: all 0.12s ease;
    }
    .tsb-split-zone.zone-media { border-color: #38bdf8; }
    .tsb-split-zone.zone-doc { border-color: #e94560; }
    .tsb-split-zone.zone-hover {
      background: rgba(233, 69, 96, 0.22); border-color: #ff6b85; transform: scale(0.995);
    }
    .tsb-split-zone.zone-media.zone-hover {
      background: rgba(56, 189, 248, 0.22); border-color: #7dd3fc;
    }
    .tsb-split-zone-sub { font-size: 12.5px; font-weight: 500; color: #93c5fd; }

    /* Unified Composer Footer inside In-Pane Comments (matches Main Items List 1:1) */
    .tsb-inpane-hint {
      font-size: 11.5px; color: #7f91a4; padding: 6px 16px 2px 16px; background: #0d1b33;
      border-top: 1px solid #1b2f52; flex-shrink: 0;
    }
    .tsb-inpane-composer {
      display: flex; align-items: center; gap: 10px; padding: 8px 16px 12px 16px;
      background: #0d1b33; flex-shrink: 0;
    }
    .tsb-inpane-textarea {
      flex: 1; min-height: 40px; max-height: 110px; resize: none;
      background: #10203d; color: #eef4ff; border: 1px solid #26406d; border-radius: 8px;
      padding: 9px 12px; font-size: 13.5px; font-family: inherit; outline: none;
    }
    .tsb-inpane-textarea:focus { border-color: #e94560; }

    /* Telegram-style Reply / Edit Preview Bar docked above composer */
    .tsb-compose-ctx-bar {
      display: none; align-items: center; justify-content: space-between; gap: 10px;
      padding: 8px 14px; background: #132544; border: 1px solid #284574;
      border-left: 3px solid #e94560; border-radius: 8px; margin: 6px 0;
    }
    .tsb-compose-ctx-bar.open { display: flex; }
    .tsb-compose-ctx-bar.mode-edit { border-left-color: #38bdf8; }
    .tsb-compose-ctx-meta { min-width: 0; flex: 1; }
    .tsb-compose-ctx-title { font-size: 12px; font-weight: 700; color: #ff7a92; }
    .tsb-compose-ctx-bar.mode-edit .tsb-compose-ctx-title { color: #7dd3fc; }
    .tsb-compose-ctx-prev {
      font-size: 12.5px; color: #c7d7f0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tsb-compose-ctx-close {
      background: transparent; border: 1px solid #2c4775; color: #9db4d8; border-radius: 6px;
      width: 26px; height: 26px; cursor: pointer; display: inline-flex; align-items: center; justify-content: center;
    }
    .tsb-compose-ctx-close:hover { background: #1d355e; color: #fff; }

    /* 1:1 Telegram Desktop Confirmation & Forward Dialogs (TSB Dark Navy/Pink Theme) */
    #tsb-tg-dialog-bg {
      display: none; position: fixed; inset: 0; z-index: 10050;
      background: rgba(6, 12, 24, 0.72); backdrop-filter: blur(3px);
      align-items: center; justify-content: center; padding: 20px;
    }
    #tsb-tg-dialog-bg.open { display: flex; }
    .tsb-tg-dialog, .tsb-tg-dialog * { box-sizing: border-box; }
    .tsb-tg-dialog {
      width: 100%; max-width: 420px; background: #10203d; border: 1px solid #27416f;
      border-radius: 14px; box-shadow: 0 18px 50px rgba(0, 0, 0, 0.55); overflow: hidden;
      color: #eef4ff; animation: tsbDlgIn 0.12s ease-out;
    }
    @keyframes tsbDlgIn { from { opacity: 0; transform: scale(0.96); } to { opacity: 1; transform: scale(1); } }
    .tsb-tg-dlg-hdr {
      padding: 16px 20px 10px 20px; font-size: 16px; font-weight: 700; color: #eef4ff;
      display: flex; align-items: center; justify-content: space-between;
    }
    .tsb-tg-dlg-body { padding: 4px 20px 14px 20px; font-size: 13.5px; color: #c7d7f0; line-height: 1.5; }
    .tsb-tg-dlg-check {
      display: flex; align-items: center; gap: 10px; margin-top: 12px; cursor: pointer;
      font-size: 13.5px; color: #eef4ff; user-select: none;
    }
    .tsb-tg-dlg-check input { width: 16px; height: 16px; accent-color: #e94560; cursor: pointer; }
    .tsb-tg-dlg-ftr {
      display: flex; justify-content: flex-end; gap: 10px; padding: 12px 20px 16px 20px;
      border-top: 1px solid #1c3157; background: #0d1a33;
    }
    .tsb-tg-dlg-btn {
      padding: 8px 16px; border-radius: 8px; font-size: 13px; font-weight: 600;
      cursor: pointer; border: 1px solid #2a4574; background: #152a50; color: #d6e4ff;
    }
    .tsb-tg-dlg-btn:hover { background: #1e396b; }
    .tsb-tg-dlg-btn.primary { background: #e94560; border-color: #e94560; color: #fff; }
    .tsb-tg-dlg-btn.primary:hover { background: #ff5572; }
    .tsb-tg-dlg-btn.danger { background: #dc2626; border-color: #dc2626; color: #fff; }
    .tsb-tg-dlg-btn.danger:hover { background: #ef4444; }
    .tsb-fwd-list {
      max-height: 240px; overflow-y: auto; margin-top: 10px; display: flex; flex-direction: column; gap: 6px;
    }
    .tsb-fwd-row {
      display: flex; align-items: center; justify-content: space-between; gap: 10px;
      padding: 9px 12px; border-radius: 8px; background: #14284c; border: 1px solid #213a66;
      cursor: pointer; color: #eef4ff; font-size: 13px; text-align: left;
    }
    .tsb-fwd-row:hover { border-color: #e94560; background: #19315e; }
    .tsb-fwd-row.selected { border-color: #e94560; background: rgba(233, 69, 96, 0.2); }

    /* Telegram-style bottom-center Toast */
    #tsb-tg-toast {
      position: fixed; left: 50%; bottom: 26px; transform: translateX(-50%) translateY(16px);
      z-index: 10100; background: #13284d; color: #eef4ff; border: 1px solid #2e4d82;
      padding: 10px 18px; border-radius: 10px; font-size: 13px; font-weight: 600;
      box-shadow: 0 10px 28px rgba(0, 0, 0, 0.45); opacity: 0; pointer-events: none;
      transition: opacity 0.16s ease, transform 0.16s ease;
    }
    #tsb-tg-toast.show { opacity: 1; transform: translateX(-50%) translateY(0); }

    /* Smart MTU Control Bar in Settings */
    .tsb-mtu-bar {
      display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 12px;
      margin-top: 12px; padding: 11px 14px; border-radius: 10px;
      background: #10203d; border: 1px solid #213863;
    }

    /* =====================================================================
       v4.16.0 1:1 Telegram Formatting Entities + SlideAnimation + SendFilesBox
       ===================================================================== */
    .tg-spoiler {
      background: rgba(148, 163, 184, 0.35); color: transparent; border-radius: 4px;
      padding: 0 3px; cursor: pointer; user-select: none;
      text-shadow: 0 0 8px rgba(203, 213, 225, 0.75); transition: all 0.18s ease;
    }
    .tg-spoiler.revealed {
      background: rgba(148, 163, 184, 0.14); color: inherit; text-shadow: none; user-select: text;
    }
    .tg-code {
      font-family: ui-monospace, Consolas, 'Cascadia Code', monospace; font-size: 0.9em;
      background: rgba(56, 189, 248, 0.14); color: #7dd3fc; padding: 1px 5px; border-radius: 4px;
      cursor: pointer;
    }
    .tg-pre {
      margin: 6px 0; background: #081326; border: 1px solid #1f355c; border-radius: 8px;
      overflow: hidden; font-family: ui-monospace, Consolas, monospace; font-size: 12px;
    }
    .tg-pre-hdr {
      display: flex; align-items: center; justify-content: space-between; padding: 4px 10px;
      background: #0d1d3a; border-bottom: 1px solid #1b3157; font-size: 11px; color: #8ea6cb;
    }
    .tg-pre-copy {
      background: transparent; border: 1px solid #2b4570; color: #cbd5e1; border-radius: 4px;
      padding: 1px 7px; font-size: 10.5px; cursor: pointer;
    }
    .tg-pre-copy:hover { background: #e94560; border-color: #e94560; color: #fff; }
    .tg-pre code { display: block; padding: 8px 10px; overflow-x: auto; color: #dbeafe; white-space: pre; }
    .tg-quote {
      margin: 5px 0; padding: 6px 10px; border-left: 3px solid #38bdf8;
      background: rgba(56, 189, 248, 0.08); border-radius: 0 7px 7px 0;
      color: #cbd5e1; font-size: 0.94em;
    }
    .tg-bot-cmd { color: #38bdf8; font-family: ui-monospace, Consolas, monospace; }

    /* Scoped In-Column Comments Slide Stage (1:1 tdesktop window_slide_animation.cpp) */
    .tsb-slide-stage {
      position: relative !important; overflow: hidden !important;
    }
    .tsb-feed-under {
      transition: transform 240ms cubic-bezier(0.075, 0.82, 0.165, 1), opacity 220ms ease;
    }
    .tsb-feed-under.slid-out {
      transform: translateX(-24%); opacity: 0.18; pointer-events: none;
    }
    #tsb-comments-inpane {
      position: absolute !important; inset: 0 !important; z-index: 30;
      margin-top: 0 !important; height: 100% !important; min-height: 0 !important;
      display: flex !important; flex-direction: column;
      background: #0d1b33; border: 1px solid #1f3358; border-radius: 10px; overflow: hidden;
      transform: translateX(100%); opacity: 0; pointer-events: none;
      transition: transform 240ms cubic-bezier(0.075, 0.82, 0.165, 1), opacity 200ms ease;
    }
    #tsb-comments-inpane.open {
      transform: translateX(0%); opacity: 1; pointer-events: auto;
    }

    /* v4.17.0 Main Composer Single-Row Flex Layout ([📎] [Write a message...] [Send]) */
    .telegram-composer {
      display: flex !important;
      align-items: center !important;
      gap: 10px !important;
      flex-wrap: nowrap !important;
    }
    .telegram-composer > #tsb-main-file-pick {
      display: none !important;
    }
    .telegram-composer > #tsb-main-attach-btn {
      flex: 0 0 38px !important;
      width: 38px !important;
      height: 38px !important;
    }
    .telegram-composer > textarea,
    #channel-compose-input {
      flex: 1 1 auto !important;
      width: auto !important;
      min-width: 0 !important;
    }
    .telegram-composer > button[type="submit"],
    #channel-compose-submit {
      flex: 0 0 auto !important;
      width: auto !important;
      min-width: 78px !important;
      height: 38px !important;
      padding: 0 20px !important;
    }

    /* Paperclip Attach Button inside Composers */
    .tsb-attach-btn {
      width: 38px; height: 38px; border-radius: 8px; border: 1px solid #294574;
      background: #132544; color: #93c5fd; cursor: pointer; display: inline-flex;
      align-items: center; justify-content: center; flex-shrink: 0; transition: all 0.14s ease;
    }
    .tsb-attach-btn:hover { background: #1c3663; border-color: #e94560; color: #fff; }

    /* Unified Main Feed+Composer Split Dropzone Overlay */
    #tsb-main-split-drop {
      display: none; position: absolute; inset: 6px; z-index: 45;
      flex-direction: column; gap: 10px; pointer-events: none;
    }
    #tsb-main-split-drop.active { display: flex; pointer-events: auto; }
    #tsb-main-split-drop .tsb-split-zone * { pointer-events: none; }
    #channel-drop-zone { display: none !important; pointer-events: none !important; }

    /* Telegram SendFilesBox (1:1 boxes/send_files_box.cpp + send_files_box_reply_header.cpp) */
    .tsb-sfb-reply {
      display: flex; align-items: center; justify-content: space-between; gap: 10px;
      padding: 8px 12px; margin-bottom: 10px; border-radius: 8px;
      background: #132544; border: 1px solid #284574; border-left: 3px solid #e94560;
    }
    .tsb-sfb-files {
      max-height: 190px; overflow-y: auto; display: flex; flex-direction: column; gap: 6px; margin-bottom: 10px;
    }
    .tsb-sfb-file {
      display: flex; align-items: center; justify-content: space-between; gap: 10px;
      padding: 8px 10px; border-radius: 8px; background: #0d1a33; border: 1px solid #1f355c;
      font-size: 12.5px; color: #eef4ff;
    }
    .tsb-sfb-mode-row {
      display: flex; gap: 8px; margin-bottom: 10px;
    }
    .tsb-sfb-mode-btn {
      flex: 1; padding: 7px 10px; border-radius: 8px; border: 1px solid #284574;
      background: #132544; color: #cbd5e1; font-size: 12.5px; font-weight: 600; cursor: pointer;
    }
    .tsb-sfb-mode-btn.active {
      background: rgba(233, 69, 96, 0.22); border-color: #e94560; color: #fff;
    }

    /* v4.19.0 Optimistic Local Sending Rows (1:1 Telegram api_sending.cpp addNewLocalMessage) */
    .tg-msg-row.tsb-optimistic {
      border-color: rgba(233, 69, 96, 0.45) !important;
      background: linear-gradient(135deg, rgba(19, 37, 68, 0.92), rgba(14, 23, 47, 0.96)) !important;
      position: relative;
    }
    .tsb-opt-thumb {
      width: 84px; height: 48px; min-width: 84px; border-radius: 7px; overflow: hidden;
      background: #081022; border: 1px solid rgba(100,181,246,0.28);
      display: flex; align-items: center; justify-content: center; font-size: 20px; color: #93c5fd; flex-shrink: 0;
    }
    .tsb-opt-thumb img { width: 100%; height: 100%; object-fit: cover; display: block; }
    .tsb-opt-bar {
      width: 100%; height: 5px; border-radius: 999px; background: rgba(255,255,255,0.1);
      overflow: hidden; margin-top: 6px;
    }
    .tsb-opt-bar-fill {
      height: 100%; background: linear-gradient(90deg, #e94560, #ff7a92);
      transition: width 0.16s ease;
    }
    .tsb-opt-bar-fill.queued { background: linear-gradient(90deg, #d97706, #fbbf24); }
    .tsb-opt-bar-fill.staging { background: linear-gradient(90deg, #2563eb, #60a5fa); }
    .tsb-opt-pill {
      display: inline-block; font-size: 10.5px; font-weight: 700; padding: 1px 7px;
      border-radius: 999px; background: rgba(233,69,96,0.2); color: #ff7a92; margin-left: 6px;
    }
    .tsb-opt-pill.queued { background: rgba(245,158,11,0.2); color: #fcd34d; }
    .tsb-opt-pill.staging { background: rgba(59,130,246,0.22); color: #93c5fd; }

    /* v4.19.0 1:1 Telegram Floating Text Formatting Toolbar */
    #tsb-fmt-toolbar {
      position: fixed; z-index: 12000; display: none; align-items: center; gap: 3px;
      padding: 4px 6px; border-radius: 9px; background: #0f1c38;
      border: 1px solid #2b4a7e; box-shadow: 0 10px 28px rgba(0,0,0,0.55);
    }
    #tsb-fmt-toolbar.open { display: inline-flex; }
    .tsb-fmt-btn {
      min-width: 28px; height: 28px; padding: 0 7px; border-radius: 6px; border: 1px solid transparent;
      background: transparent; color: #dbeafe; font-size: 12.5px; font-weight: 700; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center; transition: all 0.12s ease;
    }
    .tsb-fmt-btn:hover { background: #1d3560; border-color: #3b63a3; color: #fff; }
  `;
  const stEl = document.createElement('style');
  stEl.textContent = CSS;
  document.head.appendChild(stEl);

  // =========================================================================
  // 3. Helpers & Persistent View/Sort/Group Preferences
  // =========================================================================
  function escHtml(s) {
    return String(s || '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }
  function fmtBytes(n) {
    n = Number(n || 0);
    if (n <= 0) return '0 B';
    const u = ['B', 'KB', 'MB', 'GB', 'TB'];
    let i = 0;
    while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
    return (i === 0 ? n : n.toFixed(1)) + ' ' + u[i];
  }
  function fmtDuration(sec) {
    sec = Math.floor(Number(sec || 0));
    if (sec <= 0) return '';
    const h = Math.floor(sec / 3600);
    const m = Math.floor((sec % 3600) / 60);
    const s = sec % 60;
    const pad = v => String(v).padStart(2, '0');
    return h > 0 ? `${h}:${pad(m)}:${pad(s)}` : `${m}:${pad(s)}`;
  }
  function fmtViews(v) {
    v = Number(v || 0);
    if (v <= 0) return '';
    if (v >= 1000000) return (v / 1000000).toFixed(1) + 'M';
    if (v >= 1000) return (v / 1000).toFixed(1) + 'K';
    return String(v);
  }
  function fmtDateLabel(unix) {
    if (!unix) return '';
    const d = new Date(unix * 1000);
    const now = new Date();
    const sameDay = (a, b) => a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate();
    const yest = new Date(now); yest.setDate(now.getDate() - 1);
    if (sameDay(d, now)) return 'Today';
    if (sameDay(d, yest)) return 'Yesterday';
    return d.toLocaleDateString(undefined, { year: 'numeric', month: 'long', day: 'numeric' });
  }
  function fmtTime(unix) {
    if (!unix) return '';
    return new Date(unix * 1000).toLocaleTimeString(undefined, { hour: '2-digit', minute: '2-digit', hour12: false });
  }
  function fmtFullDate(unix) {
    if (!unix) return '--';
    return new Date(unix * 1000).toLocaleString();
  }
  function classifyItemType(it) {
    if (!it.has_media) return 'Text-only';
    const m = (it.mime_type || '').toLowerCase();
    if (m.startsWith('video/')) return 'Video';
    if (m.startsWith('image/')) return 'Image';
    if (m.startsWith('audio/')) return 'Audio';
    return 'Document';
  }

  // =========================================================================
  // v4.7.0 Universal Extension-Matched 16:9 Thumbnail Generator (Zero Broken Imgs)
  // =========================================================================
  function getItemExt(it) {
    const fn = String(it.file_name || '').trim();
    const dot = fn.lastIndexOf('.');
    if (dot >= 0 && dot < fn.length - 1) return fn.slice(dot + 1).toUpperCase().slice(0, 6);
    const m = String(it.mime_type || '').toLowerCase();
    if (m.includes('video')) return 'VIDEO';
    if (m.includes('image')) return 'IMG';
    if (m.includes('audio')) return 'AUDIO';
    if (m.includes('pdf')) return 'PDF';
    if (m.includes('zip') || m.includes('rar') || m.includes('7z')) return 'ZIP';
    if (!it.has_media) {
      if (/https?:\/\//i.test(it.text || '')) return 'LINK';
      return 'TEXT';
    }
    return 'FILE';
  }

  function makeExtThumbDataUri(it) {
    const ext = getItemExt(it);
    const palette = {
      TXT: ['#0ea5e9', '#0369a1', 'DOC'], MD: ['#0ea5e9', '#0369a1', 'DOC'], LOG: ['#0ea5e9', '#0369a1', 'DOC'],
      APK: ['#10b981', '#047857', 'APP'], EXE: ['#6366f1', '#4338ca', 'APP'], MSI: ['#6366f1', '#4338ca', 'APP'],
      PDF: ['#ef4444', '#b91c1c', 'PDF'], DOC: ['#3b82f6', '#1d4ed8', 'DOC'], DOCX: ['#3b82f6', '#1d4ed8', 'DOC'],
      ZIP: ['#f59e0b', '#b45309', 'ARC'], RAR: ['#f59e0b', '#b45309', 'ARC'], '7Z': ['#f59e0b', '#b45309', 'ARC'], TAR: ['#f59e0b', '#b45309', 'ARC'],
      MP3: ['#ec4899', '#be185d', 'AUD'], FLAC: ['#ec4899', '#be185d', 'AUD'], WAV: ['#ec4899', '#be185d', 'AUD'], OGG: ['#ec4899', '#be185d', 'AUD'], AUDIO: ['#ec4899', '#be185d', 'AUD'],
      MP4: ['#f43f72', '#be123c', 'VID'], MKV: ['#f43f72', '#be123c', 'VID'], WEBM: ['#f43f72', '#be123c', 'VID'], VIDEO: ['#f43f72', '#be123c', 'VID'],
      JPG: ['#8b5cf6', '#6d28d9', 'IMG'], PNG: ['#8b5cf6', '#6d28d9', 'IMG'], WEBP: ['#8b5cf6', '#6d28d9', 'IMG'], IMG: ['#8b5cf6', '#6d28d9', 'IMG'],
      LINK: ['#06b6d4', '#0e7490', 'URL'], TEXT: ['#38bdf8', '#1e40af', 'MSG']
    };
    const [c1, c2, kind] = palette[ext] || ['#64748b', '#334155', 'FILE'];
    const safeExt = ext.replace(/[^A-Z0-9+]/g, '').slice(0, 6) || 'FILE';
    let glyph = '';
    if (kind === 'AUD') {
      glyph = `<rect x="28" y="34" width="6" height="22" rx="3" fill="${c1}"/><rect x="38" y="24" width="6" height="42" rx="3" fill="${c1}"/><rect x="48" y="30" width="6" height="30" rx="3" fill="${c1}"/><rect x="58" y="20" width="6" height="50" rx="3" fill="${c1}"/><rect x="68" y="32" width="6" height="26" rx="3" fill="${c1}"/>`;
    } else if (kind === 'APP') {
      glyph = `<rect x="30" y="22" width="44" height="44" rx="10" fill="${c1}" opacity="0.22" stroke="${c1}" stroke-width="2.5"/><path d="M44 44h16M52 36v16" stroke="${c1}" stroke-width="3" stroke-linecap="round"/>`;
    } else if (kind === 'ARC') {
      glyph = `<rect x="30" y="22" width="44" height="44" rx="7" fill="${c1}" opacity="0.2" stroke="${c1}" stroke-width="2.2"/><path d="M52 24v40M47 30h10M47 38h10M47 46h10M47 54h10" stroke="${c1}" stroke-width="2.4" stroke-linecap="round"/>`;
    } else if (kind === 'URL') {
      glyph = `<circle cx="52" cy="45" r="19" fill="${c1}" opacity="0.18" stroke="${c1}" stroke-width="2.2"/><ellipse cx="52" cy="45" rx="9" ry="19" fill="none" stroke="${c1}" stroke-width="1.8"/><line x1="33" y1="45" x2="71" y2="45" stroke="${c1}" stroke-width="1.8"/>`;
    } else {
      glyph = `<path d="M32 20h28l12 12v36a4 4 0 0 1-4 4H32a4 4 0 0 1-4-4V24a4 4 0 0 1 4-4z" fill="${c1}" opacity="0.18" stroke="${c1}" stroke-width="2.2"/><path d="M60 20v12h12" fill="none" stroke="${c1}" stroke-width="2.2"/><line x1="37" y1="42" x2="63" y2="42" stroke="#cbd5e1" stroke-width="2.4" stroke-linecap="round"/><line x1="37" y1="51" x2="59" y2="51" stroke="#94a3b8" stroke-width="2.4" stroke-linecap="round"/><line x1="37" y1="60" x2="52" y2="60" stroke="#94a3b8" stroke-width="2.4" stroke-linecap="round"/>`;
    }
    const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 160 90"><defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0%" stop-color="#0f1b33"/><stop offset="100%" stop-color="#091122"/></linearGradient></defs><rect width="160" height="90" fill="url(#g)"/><rect x="1.5" y="1.5" width="157" height="87" rx="6" fill="none" stroke="${c1}" stroke-opacity="0.35" stroke-width="1.5"/>${glyph}<rect x="86" y="31" width="58" height="28" rx="7" fill="${c2}" stroke="${c1}" stroke-width="1.5"/><text x="115" y="49" text-anchor="middle" font-family="Segoe UI,system-ui,sans-serif" font-size="13" font-weight="800" fill="#ffffff">${safeExt}</text></svg>`;
    return 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(svg);
  }

  // 1:1 Port of tdesktop api/api_text_entities.cpp — renders all Telegram TextEntity types via UTF-16 offsets
  function formatTelegramText(text, entities) {
    const raw = String(text || '');
    if (!raw) return '';
    const ents = Array.isArray(entities) ? entities.filter(e => e && typeof e.offset === 'number' && typeof e.length === 'number' && e.length > 0) : [];
    if (!ents.length) {
      let html = escHtml(raw).replace(/\n/g, '<br>');
      html = html.replace(/`([^`]+)`/g, '<code class="tg-code" title="Click to copy">$1</code>');
      html = html.replace(/(https?:\/\/[^\s<]+)/g, '<a class="tg-link" href="$1" target="_blank" rel="noopener">$1</a>');
      html = html.replace(/(^|[\s(>])(#[A-Za-z0-9_]*[A-Za-z][A-Za-z0-9_]*)/g, '$1<span class="tg-hashtag" data-tag="$2">$2</span>');
      html = html.replace(/(^|[\s(>])(@[A-Za-z0-9_]{3,})/g, '$1<span class="tg-mention" data-mention="$2">$2</span>');
      return html;
    }

    // Collect boundary points across all entities so overlapping/nested entities (e.g. Bold + Italic + Spoiler) render cleanly
    const ptsSet = new Set([0, raw.length]);
    const normEnts = [];
    for (const e of ents) {
      const a = Math.max(0, Math.min(raw.length, e.offset));
      const b = Math.max(a, Math.min(raw.length, e.offset + e.length));
      if (b <= a) continue;
      const tObj = (e.type && typeof e.type === 'object') ? e.type : {};
      const tName = tObj['@type'] || (typeof e.type === 'string' ? e.type : '');
      normEnts.push({ a, b, tName, tObj });
      ptsSet.add(a);
      ptsSet.add(b);
    }
    const pts = Array.from(ptsSet).sort((x, y) => x - y);

    let out = '';
    for (let i = 0; i < pts.length - 1; i++) {
      const s0 = pts[i], s1 = pts[i + 1];
      if (s1 <= s0) continue;
      const segText = raw.slice(s0, s1);
      const active = normEnts.filter(e => e.a <= s0 && e.b >= s1);

      // Handle block-level Pre / PreCode directly when matching exact entity span
      const preEnt = active.find(e => e.tName === 'textEntityTypePre' || e.tName === 'textEntityTypePreCode');
      if (preEnt) {
        const lang = preEnt.tObj.language || 'code';
        out += `<pre class="tg-pre"><div class="tg-pre-hdr"><span>${escHtml(lang)}</span><button type="button" class="tg-pre-copy" data-copy-pre="1">Copy</button></div><code>${escHtml(segText)}</code></pre>`;
        continue;
      }

      let chunk = escHtml(segText).replace(/\n/g, '<br>');
      for (const e of active) {
        switch (e.tName) {
          case 'textEntityTypeBold': chunk = `<strong>${chunk}</strong>`; break;
          case 'textEntityTypeItalic': chunk = `<em>${chunk}</em>`; break;
          case 'textEntityTypeUnderline': chunk = `<u>${chunk}</u>`; break;
          case 'textEntityTypeStrikethrough': chunk = `<s>${chunk}</s>`; break;
          case 'textEntityTypeSpoiler': chunk = `<span class="tg-spoiler" data-spoiler="1" title="Click to reveal spoiler">${chunk}</span>`; break;
          case 'textEntityTypeCode': chunk = `<code class="tg-code" data-copy-code="1" title="Click to copy">${chunk}</code>`; break;
          case 'textEntityTypeBlockQuote':
          case 'textEntityTypeExpandableBlockQuote': chunk = `<blockquote class="tg-quote">${chunk}</blockquote>`; break;
          case 'textEntityTypeTextUrl': {
            const u = e.tObj.url || '#';
            chunk = `<a class="tg-link" href="${escHtml(u)}" target="_blank" rel="noopener">${chunk}</a>`;
            break;
          }
          case 'textEntityTypeUrl': {
            const href = /^https?:\/\//i.test(segText) ? segText : ('https://' + segText);
            chunk = `<a class="tg-link" href="${escHtml(href)}" target="_blank" rel="noopener">${chunk}</a>`;
            break;
          }
          case 'textEntityTypeEmailAddress': chunk = `<a class="tg-link" href="mailto:${escHtml(segText)}">${chunk}</a>`; break;
          case 'textEntityTypePhoneNumber': chunk = `<a class="tg-link" href="tel:${escHtml(segText)}">${chunk}</a>`; break;
          case 'textEntityTypeHashtag':
          case 'textEntityTypeCashtag': chunk = /[A-Za-z\p{L}]/u.test(segText) ? `<span class="tg-hashtag" data-tag="${escHtml(segText)}">${chunk}</span>` : chunk; break;
          case 'textEntityTypeMention':
          case 'textEntityTypeMentionName': chunk = `<span class="tg-mention" data-mention="${escHtml(segText)}">${chunk}</span>`; break;
          case 'textEntityTypeBotCommand': chunk = `<span class="tg-bot-cmd">${chunk}</span>`; break;
          case 'textEntityTypeCustomEmoji': chunk = `<span class="tg-custom-emoji" title="Custom Emoji">${chunk}</span>`; break;
          case 'textEntityTypeDateTime': chunk = `<span class="tg-datetime" style="text-decoration:underline dotted;">${chunk}</span>`; break;
          case 'textEntityTypeMediaTimestamp': chunk = `<span class="tg-link">${chunk}</span>`; break;
          case 'textEntityTypeBankCardNumber':
          case 'textEntityTypeTonAddress': chunk = `<code class="tg-code" data-copy-code="1" title="Click to copy">${chunk}</code>`; break;
          default: break;
        }
      }
      out += chunk;
    }
    return out;
  }

  // 1:1 TDLib RichText & PageBlock (pageBlockTable, headings, lists, quotes, details, math) renderer
  function renderTelegramRichText(rt, inCode) {
    if (!rt) return '';
    if (typeof rt === 'string') return inCode ? escHtml(rt) : formatTelegramText(rt, []);
    const t = rt['@type'] || '';
    switch (t) {
      case 'richTextPlain':
        return inCode ? escHtml(rt.text || '') : formatTelegramText(rt.text || '', []);
      case 'richTextBold':
        return `<strong>${renderTelegramRichText(rt.text)}</strong>`;
      case 'richTextItalic':
        return `<em>${renderTelegramRichText(rt.text)}</em>`;
      case 'richTextUnderline':
        return `<u style="text-underline-offset:2px;">${renderTelegramRichText(rt.text)}</u>`;
      case 'richTextStrikethrough':
        return `<s>${renderTelegramRichText(rt.text)}</s>`;
      case 'richTextSpoiler':
        return `<span class="tg-spoiler" data-spoiler="1" title="Click to reveal spoiler">${renderTelegramRichText(rt.text)}</span>`;
      case 'richTextSubscript':
        return `<sub>${renderTelegramRichText(rt.text)}</sub>`;
      case 'richTextSuperscript':
        return `<sup>${renderTelegramRichText(rt.text)}</sup>`;
      case 'richTextMarked':
        return `<mark class="tg-marked">${renderTelegramRichText(rt.text)}</mark>`;
      case 'richTextFixed':
        return `<code class="tg-code" data-copy-code="1" title="Click to copy">${renderTelegramRichText(rt.text, true)}</code>`;
      case 'richTextUrl': {
        const u = rt.url || '#';
        return `<a class="tg-link" href="${escHtml(u)}" target="_blank" rel="noopener">${renderTelegramRichText(rt.text)}</a>`;
      }
      case 'richTextEmailAddress':
        return `<a class="tg-link" href="mailto:${escHtml(rt.email_address || '')}">${renderTelegramRichText(rt.text)}</a>`;
      case 'richTextPhoneNumber':
        return `<a class="tg-link" href="tel:${escHtml(rt.phone_number || '')}">${renderTelegramRichText(rt.text)}</a>`;
      case 'richTextHashtag': {
        const tag = rt.hashtag || '';
        return `<span class="tg-hashtag" data-tag="${escHtml(tag)}">${renderTelegramRichText(rt.text) || escHtml(tag)}</span>`;
      }
      case 'richTextCashtag': {
        const tag = rt.cashtag || '';
        return `<span class="tg-hashtag" data-tag="${escHtml(tag)}">${renderTelegramRichText(rt.text) || escHtml(tag)}</span>`;
      }
      case 'richTextMention':
      case 'richTextMentionName':
        return `<span class="tg-mention">${renderTelegramRichText(rt.text)}</span>`;
      case 'richTextBotCommand':
        return `<span class="tg-bot-cmd">${renderTelegramRichText(rt.text)}</span>`;
      case 'richTextCustomEmoji':
        return `<span class="tg-custom-emoji">${escHtml(rt.alternative_text || '')}</span>`;
      case 'richTextDateTime':
        return `<span class="tg-datetime">${renderTelegramRichText(rt.text)}</span>`;
      case 'richTextMathematicalExpression':
        return `<code class="tg-code tg-math">${escHtml(rt.expression || '')}</code>`;
      case 'richTexts':
        return Array.isArray(rt.texts) ? rt.texts.map(x => renderTelegramRichText(x, inCode)).join('') : '';
      default:
        return rt.text ? renderTelegramRichText(rt.text) : '';
    }
  }

  function renderTelegramPageBlock(blk) {
    if (!blk || typeof blk !== 'object') return '';
    const bt = blk['@type'] || '';
    switch (bt) {
      case 'pageBlockTable': {
        const capHtml = blk.caption ? renderTelegramRichText(blk.caption) : '';
        const cls = ['tg-rich-table'];
        if (blk.is_bordered !== false) cls.push('is-bordered');
        if (blk.is_striped) cls.push('is-striped');
        if (blk.is_compact) cls.push('is-compact');
        const rows = Array.isArray(blk.cells) ? blk.cells : [];
        let thead = '', tbody = '';
        rows.forEach((row, rIdx) => {
          if (!Array.isArray(row)) return;
          const allHeader = row.length > 0 && row.every(c => c && c.is_header);
          const cellsHtml = row.map(cell => {
            if (!cell || typeof cell !== 'object') return '<td></td>';
            const tag = cell.is_header ? 'th' : 'td';
            const cs = cell.colspan > 1 ? ` colspan="${Number(cell.colspan)}"` : '';
            const rs = cell.rowspan > 1 ? ` rowspan="${Number(cell.rowspan)}"` : '';
            let align = '';
            const alType = cell.align && cell.align['@type'] || '';
            if (alType.includes('Center')) align = 'text-align:center;';
            else if (alType.includes('Right')) align = 'text-align:right;';
            let valign = '';
            const vlType = cell.valign && cell.valign['@type'] || '';
            if (vlType.includes('Top')) valign = 'vertical-align:top;';
            else if (vlType.includes('Bottom')) valign = 'vertical-align:bottom;';
            const st = (align || valign) ? ` style="${align}${valign}"` : '';
            return `<${tag}${cs}${rs}${st}>${renderTelegramRichText(cell.text)}</${tag}>`;
          }).join('');
          if (allHeader && rIdx === 0) thead += `<tr>${cellsHtml}</tr>`;
          else tbody += `<tr>${cellsHtml}</tr>`;
        });
        return `<div class="tg-rich-table-wrap">${capHtml ? `<div class="tg-rich-table-cap">${capHtml}</div>` : ''}<table class="${cls.join(' ')}">${thead ? `<thead>${thead}</thead>` : ''}<tbody>${tbody}</tbody></table></div>`;
      }
      case 'pageBlockTitle':
      case 'pageBlockHeader':
        return `<div class="tg-rich-h1">${renderTelegramRichText(blk.title || blk.header)}</div>`;
      case 'pageBlockSubtitle':
      case 'pageBlockSubheader':
      case 'pageBlockSectionHeading':
      case 'pageBlockKicker':
        return `<div class="tg-rich-h2">${renderTelegramRichText(blk.subtitle || blk.subheader || blk.text || blk.kicker)}</div>`;
      case 'pageBlockParagraph':
        return `<div class="tg-rich-p">${renderTelegramRichText(blk.text)}</div>`;
      case 'pageBlockPreformatted':
        return `<pre class="tg-pre"><div class="tg-pre-hdr"><span>${escHtml(blk.language || 'code')}</span><button type="button" class="tg-pre-copy" data-copy-pre="1">Copy</button></div><code>${renderTelegramRichText(blk.text)}</code></pre>`;
      case 'pageBlockBlockQuote':
      case 'pageBlockExpandableBlockQuote':
        return `<blockquote class="tg-quote">${renderTelegramPageBlocks(blk.blocks)}${blk.credit ? `<div style="font-size:11.5px;opacity:0.75;margin-top:4px;">— ${renderTelegramRichText(blk.credit)}</div>` : ''}</blockquote>`;
      case 'pageBlockPullQuote':
        return `<blockquote class="tg-quote">${renderTelegramRichText(blk.text)}</blockquote>`;
      case 'pageBlockDivider':
        return '<hr class="tg-rich-divider">';
      case 'pageBlockList': {
        const items = Array.isArray(blk.items) ? blk.items : [];
        return `<ul class="tg-rich-list">${items.map(li => `<li>${li.has_checkbox ? (li.is_checked ? '☑ ' : '☐ ') : (li.label ? escHtml(li.label) + ' ' : '')}${renderTelegramPageBlocks(li.blocks)}</li>`).join('')}</ul>`;
      }
      case 'pageBlockDetails':
        return `<details class="tg-rich-details"${blk.is_open ? ' open' : ''}><summary>${renderTelegramRichText(blk.header)}</summary><div style="margin-top:6px;">${renderTelegramPageBlocks(blk.blocks)}</div></details>`;
      case 'pageBlockFooter':
        return `<div style="font-size:12px;color:#94a3b8;">${renderTelegramRichText(blk.footer)}</div>`;
      case 'pageBlockMathematicalExpression':
        return `<code class="tg-code tg-math">${escHtml(blk.expression || '')}</code>`;
      default:
        if (Array.isArray(blk.blocks)) return renderTelegramPageBlocks(blk.blocks);
        if (blk.text) return `<div class="tg-rich-p">${renderTelegramRichText(blk.text)}</div>`;
        return '';
    }
  }

  function renderTelegramPageBlocks(blocks) {
    if (!Array.isArray(blocks) || !blocks.length) return '';
    return `<div class="tg-rich-wrap">${blocks.map(renderTelegramPageBlock).join('')}</div>`;
  }

  // Interactive Spoiler click-to-reveal & Code click-to-copy (exact Telegram Desktop behavior)
  document.addEventListener('click', (e) => {
    const sp = e.target && e.target.closest ? e.target.closest('.tg-spoiler') : null;
    if (sp) { e.stopPropagation(); sp.classList.toggle('revealed'); return; }
    const cp = e.target && e.target.closest ? e.target.closest('.tg-pre-copy') : null;
    if (cp) {
      e.stopPropagation();
      const codeEl = cp.closest('.tg-pre')?.querySelector('code');
      if (codeEl) navigator.clipboard.writeText(codeEl.textContent || '').then(() => showTgToast('Code copied to clipboard')).catch(() => {});
      return;
    }
    const ic = e.target && e.target.closest ? e.target.closest('.tg-code') : null;
    if (ic) {
      e.stopPropagation();
      navigator.clipboard.writeText(ic.textContent || '').then(() => showTgToast('Copied: ' + (ic.textContent || '').slice(0, 32))).catch(() => {});
    }
  });

  try {
    if (!localStorage.getItem('tsb_sort_v423_migrated')) {
      localStorage.setItem('tsb_sort_by', 'date-asc');
      localStorage.setItem('tsb_sort_v423_migrated', '1');
    }
  } catch (_) {}
  const viewPrefs = {
    mode: localStorage.getItem('tsb_view_mode') || 'details-thumbs',
    sortBy: localStorage.getItem('tsb_sort_by') || 'date-asc',
    groupBy: localStorage.getItem('tsb_group_by') || 'date'
  };
  window.TSBViewPrefs = viewPrefs;

  function saveViewPrefs() {
    try {
      localStorage.setItem('tsb_view_mode', viewPrefs.mode);
      localStorage.setItem('tsb_sort_by', viewPrefs.sortBy);
      localStorage.setItem('tsb_group_by', viewPrefs.groupBy);
    } catch (_) {}
  }

  // =========================================================================
  // 4. Reactive Data Store, Hot-Reload Search/Filter, Explorer Multi-Selection
  // =========================================================================
  const tgItemCache = new Map();
  let tgMasterItems = [];
  let tgSearchResults = null;
  let committedSearchTags = [];   // Unfiltered channel items (restored instantly when search cleared!)
  let tgVisibleItems = [];

  const selState = { orderedIds: [], anchorId: 0, focusId: 0 };
  window.TSBSelection = selState;

  let __tsbHasMoreOlder = true;
  let __tsbLoadingOlder = false;
  let __tsbInHistoryWindow = false;
  let __tsbRenderedChatId = '';
  let __tsbRenderedMode = '';
  let __tsbAtBottomPinned = true;
  let __tsbChatOpenUntil = 0;
  let __tsbJumpLockUntil = 0;
  let __tsbChatSwitchGen = 0;
  let __tsbLastActiveChatId = '';
  let __tsbPendingRestore = null;
  let __tsbChatScrollMem = {};
  try {
    const rawMem = JSON.parse(localStorage.getItem('tsb_chat_scroll_mem_v1') || '{}');
    if (rawMem && typeof rawMem === 'object') __tsbChatScrollMem = rawMem;
  } catch (_) {}

  function persistChatScrollMem() {
    try { localStorage.setItem('tsb_chat_scroll_mem_v1', JSON.stringify(__tsbChatScrollMem)); } catch (_) {}
  }

  function saveCurrentChatScrollState(explicitChatId) {
    const cid = String(explicitChatId || __tsbLastActiveChatId || getActiveChatId() || '');
    const feed = document.getElementById('channel-items');
    if (!cid || !feed) return;
    const rows = Array.from(feed.querySelectorAll('.tg-msg-row[data-message-id]'));
    if (!rows.length) return;
    const dist = feed.scrollHeight - feed.scrollTop - feed.clientHeight;
    if ((__tsbAtBottomPinned || dist <= 28) && !__tsbInHistoryWindow) {
      __tsbChatScrollMem[cid] = { atBottom: true, anchorMsgId: 0, anchorOffsetPx: 0, inHistoryWindow: false };
      persistChatScrollMem();
      return;
    }
    // Find topmost visible message row (1:1 with Telegram Desktop History::scrollTopItem + scrollTopOffset)
    const st = feed.scrollTop;
    let anchor = rows[0];
    for (const r of rows) {
      if (r.offsetTop + r.offsetHeight > st + 4) { anchor = r; break; }
    }
    const mid = Number(anchor.dataset.messageId || 0);
    if (mid > 0) {
      __tsbChatScrollMem[cid] = {
        atBottom: false,
        anchorMsgId: mid,
        anchorOffsetPx: Math.round(st - anchor.offsetTop),
        inHistoryWindow: !!__tsbInHistoryWindow
      };
      persistChatScrollMem();
    }
  }
  window.__tsbGetChatScrollMem = () => __tsbChatScrollMem;

  const _origFetch = window.fetch.bind(window);
  window.fetch = async function (input, init) {
    const reqUrl = typeof input === 'string' ? input : (input && input.url ? input.url : '');
    // Amputate legacy app.js bottom-scroll infinite pagination loop!
    // Older messages are ONLY fetched via explicit top-scroll (tsb_top_page=1), search, or instant /around jump.
    if (reqUrl.includes('/api/channel-browser/items') && reqUrl.includes('offset_id=') && !reqUrl.includes('tsb_top_page=1')) {
      return new Response('[]', { status: 200, headers: { 'Content-Type': 'application/json' } });
    }
    const resp = await _origFetch(input, init);
    try {
      const url = reqUrl;
      if (url.includes('/api/channel-browser/items') && resp.ok) {
        const clone = resp.clone();
        clone.json().then(arr => {
          if (Array.isArray(arr)) {
            const isQueryFetch = url.includes('&q=') || url.includes('?q=');
            // Guard against stale fast-switch responses from a previous chat!
            const mCid = url.match(/[?&]chat_id=([^&]+)/);
            const reqCid = mCid ? decodeURIComponent(mCid[1]) : '';
            const curCid = String(getActiveChatId() || '');
            if (reqCid && curCid && reqCid !== curCid && !isQueryFetch) return;
            if (!url.includes('offset_id=')) {
              if (isQueryFetch) {
                tgSearchResults = arr.slice();
              } else {
                tgMasterItems = arr.slice();
                __tsbHasMoreOlder = arr.length >= 15;
                __tsbInHistoryWindow = false;
                if (!committedSearchTags.length) tgSearchResults = null;
              }
              const __curSelChat = String(typeof getActiveChatId === 'function' ? getActiveChatId() : '');
              if (window.__tsbLastSelChatId !== __curSelChat) {
                window.__tsbLastSelChatId = __curSelChat;
                selState.orderedIds = [];
                selState.anchorId = 0;
                selState.focusId = 0;
              } else if (selState.orderedIds.length) {
                // Keep valid selected IDs across silent refreshes of the same chat
                const validSet = new Set((isQueryFetch ? tgSearchResults : tgMasterItems).map(x => Number(x.message_id)));
                selState.orderedIds = selState.orderedIds.filter(id => validSet.has(Number(id)) || tgItemCache.has(Number(id)));
              }
              if (!isQueryFetch && __curSelChat && typeof window.__tsbFetchChatTotalCount === 'function') {
                window.__tsbFetchChatTotalCount(__curSelChat);
              }
            } else if (!isQueryFetch) {
              const seen = new Set(tgMasterItems.map(x => x.message_id));
              for (const x of arr) if (!seen.has(x.message_id)) tgMasterItems.push(x);
            } else {
              if (!tgSearchResults) tgSearchResults = [];
              const seen = new Set(tgSearchResults.map(x => x.message_id));
              for (const x of arr) if (!seen.has(x.message_id)) tgSearchResults.push(x);
            }
            for (const x of arr) tgItemCache.set(Number(x.message_id), x);
            if (typeof hydrateSpecialMessagesFromCache === 'function') hydrateSpecialMessagesFromCache(arr);
            setTimeout(() => {
              if (!window.__tsbFilterHydrated) {
                window.__tsbFilterHydrated = true;
                ensureAllFilterOption();
                applyFilterStateToCheckboxes(uiStateCache);
                bindUiStatePersistence();
              }
              applyLiveFilterSortAndRender(true);
            }, 25);
          }
        }).catch(() => {});
      }
    } catch (_) {}
    return resp;
  };

  function getActiveChannelTitle() {
    const sel = document.getElementById('channel-select');
    if (sel && sel.selectedIndex >= 0 && sel.options[sel.selectedIndex]) {
      return sel.options[sel.selectedIndex].textContent.trim();
    }
    return 'Channel';
  }

  function classifyFilterBucket(it) {
    const m = String(it.mime_type || '').toLowerCase();
    const mt = String(it.media_type || it.kind || '').toLowerCase();
    const ext = getItemExt(it);
    const isMediaMime = m.startsWith('video/') || m.startsWith('image/') || m.startsWith('audio/');
    const isMediaKind = ['video', 'photo', 'image', 'audio', 'voice', 'animation', 'gif', 'sticker', 'video_note'].includes(mt);
    const isMediaExt = ['MP4', 'MKV', 'WEBM', 'MOV', 'AVI', 'JPG', 'JPEG', 'PNG', 'WEBP', 'GIF', 'MP3', 'FLAC', 'WAV', 'OGG', 'M4A', 'OPUS'].includes(ext);
    if (isMediaMime || isMediaKind || isMediaExt) return 'media';
    if (!it.has_media && !it.file_name) return 'text';
    return 'other';
  }

  function getActiveFilterFlags() {
    let showMedia = true, showText = false, showOther = false;
    const boxes = Array.from(document.querySelectorAll('input[type="checkbox"]'));
    let foundAny = false;
    for (const cb of boxes) {
      const lbl = (cb.parentElement ? cb.parentElement.textContent : '').trim().toLowerCase();
      if (lbl === 'media') { showMedia = cb.checked; foundAny = true; }
      else if (lbl === 'text-only') { showText = cb.checked; foundAny = true; }
      else if (lbl === 'other') { showOther = cb.checked; foundAny = true; }
    }
    if (window.__tsbItemTypeFilter) {
      const m = window.__tsbItemTypeFilter;
      if (m === 'media') return { showMedia: true, showText: false, showOther: false };
      if (m === 'text') return { showMedia: false, showText: true, showOther: false };
      return { showMedia: true, showText: true, showOther: true };
    }
    if (!foundAny) return { showMedia: true, showText: true, showOther: true };
    return { showMedia, showText, showOther };
  }

  function updateFilterButtonLabel() {
    const { showMedia, showText, showOther } = getActiveFilterFlags();
    const allCb = document.getElementById('tsb-filter-all-cb');
    if (allCb) allCb.checked = (showMedia && showText && showOther);
    const btn = document.getElementById('channel-filter-toggle');
    if (!btn) return;
    let label = 'All';
    if (showMedia && showText && showOther) label = 'All';
    else if (showMedia && !showText && !showOther) label = 'Media Only';
    else if (!showMedia && showText && !showOther) label = 'Text Only';
    else if (!showMedia && !showText && showOther) label = 'Other Only';
    else if (showMedia && showText) label = 'Media + Text';
    else if (showMedia && showOther) label = 'Media + Other';
    else if (showText && showOther) label = 'Text + Other';
    else label = 'None';
    btn.textContent = label + ' ▾';
  }

  function ensureAllFilterOption() {
    if (document.getElementById('tsb-filter-all-cb')) return;
    const mediaCb = Array.from(document.querySelectorAll('input[type="checkbox"]')).find(cb =>
      (cb.parentElement ? cb.parentElement.textContent : '').trim().toLowerCase() === 'media'
    );
    if (!mediaCb || !mediaCb.parentElement || !mediaCb.parentElement.parentElement) return;
    const menu = mediaCb.parentElement.parentElement;
    const allLbl = document.createElement('label');
    allLbl.className = mediaCb.parentElement.className || '';
    allLbl.style.cssText = 'display:flex;align-items:center;gap:8px;padding:4px 6px;border-bottom:1px solid rgba(255,255,255,0.1);margin-bottom:4px;font-weight:600;cursor:pointer;';
    allLbl.innerHTML = '<input type="checkbox" id="tsb-filter-all-cb"> All';
    menu.insertBefore(allLbl, menu.firstChild);
    const allCb = allLbl.querySelector('#tsb-filter-all-cb');
    allCb.addEventListener('change', () => {
      const checked = allCb.checked;
      Array.from(menu.querySelectorAll('input[type="checkbox"]')).forEach(cb => {
        if (cb === allCb) return;
        cb.checked = checked;
      });
      updateFilterButtonLabel();
      applyLiveFilterSortAndRender(true);
    });
    // Default to All checked on fresh start unless ui_state overrides
    if (!window.__tsbFilterExplicitlySet) {
      allCb.checked = true;
      Array.from(menu.querySelectorAll('input[type="checkbox"]')).forEach(cb => { cb.checked = true; });
    }
    updateFilterButtonLabel();
  }

  function getSearchTerms() {
    return committedSearchTags.slice();
  }

  function isCaseSensitiveActive() {
    const btn = Array.from(document.querySelectorAll('button')).find(b => b.textContent.trim() === 'A/a');
    return btn ? (btn.classList.contains('active') || btn.getAttribute('aria-pressed') === 'true') : false;
  }

  function applyLiveFilterSortAndRender(force) {
    const feed = document.getElementById('channel-items');
    if (!feed) return;
    const sourceItems = (tgSearchResults !== null && committedSearchTags.length > 0) ? tgSearchResults : tgMasterItems;
    if (!sourceItems.length && !committedSearchTags.length && !tgMasterItems.length) return;
    const { showMedia, showText, showOther } = getActiveFilterFlags();
    const terms = getSearchTerms();
    const caseSens = isCaseSensitiveActive();

    updateFilterButtonLabel();
    if (typeof window.__tsbSyncBox3FilterCounts === 'function') {
      try { window.__tsbSyncBox3FilterCounts(sourceItems); } catch (_) {}
    }
    const mediaSub = window.__tsbItemMediaSubFilter || 'all';
    let list = sourceItems.filter(it => {
      const bucket = classifyFilterBucket(it);
      if (bucket === 'media' && !showMedia) return false;
      if (bucket === 'text' && !showText) return false;
      if (bucket === 'other' && !showOther) return false;
      if (bucket === 'media' && showMedia && !showText && mediaSub !== 'all') {
        const kind = classifyItemType(it).toLowerCase();
        if (mediaSub === 'video' && kind !== 'video') return false;
        if (mediaSub === 'photo' && kind !== 'image') return false;
        if (mediaSub === 'document' && kind !== 'document') return false;
        if (mediaSub === 'audio' && kind !== 'audio') return false;
      }
      if (terms.length > 0) {
        const hay = `${it.text || ''} ${it.file_name || ''} #${it.message_id}`;
        const hCmp = caseSens ? hay : hay.toLowerCase();
        for (const t of terms) {
          const needle = caseSens ? t : t.toLowerCase();
          if (!hCmp.includes(needle)) return false;
        }
      }
      return true;
    });

    // Apply Group By primary order (prevents duplicate group headers) + Sort By secondary order
    const getName = it => (it.text || it.file_name || '').toLowerCase();
    const typeRank = { Video: 0, Audio: 1, Image: 2, Document: 3, Text: 4 };
    list.sort((a, b) => {
      if (viewPrefs.groupBy === 'type') {
        const ra = typeRank[classifyItemType(a)] ?? 9;
        const rb = typeRank[classifyItemType(b)] ?? 9;
        if (ra !== rb) return ra - rb;
      }
      switch (viewPrefs.sortBy) {
        case 'date-asc':  return (((a.date_unix || a.date || 0) || 0) - ((b.date_unix || b.date || 0) || 0)) || ((a.message_id || 0) - (b.message_id || 0));
        case 'name-asc':  return getName(a).localeCompare(getName(b));
        case 'name-desc': return getName(b).localeCompare(getName(a));
        case 'size-desc': return ((b.file_size || b.size || 0) || 0) - ((a.file_size || a.size || 0) || 0);
        case 'size-asc':  return ((a.file_size || a.size || 0) || 0) - ((b.file_size || b.size || 0) || 0);
        case 'id-desc':   return (b.message_id || 0) - (a.message_id || 0);
        default:          return ((b.date_unix || b.date || 0) || 0) - ((a.date_unix || a.date || 0) || 0);
      }
    });

    tgVisibleItems = list;

    // Update status line immediately
    const statusLine = document.getElementById('channel-status-line') ||
      Array.from(document.querySelectorAll('div, p, span')).find(el => el.children.length === 0 && /Loaded \d+ message\(s\)/.test(el.textContent));
    const qNote = terms.length ? ` matching [${terms.join(', ')}]` : '';
    const __actChatKey = String(typeof getActiveChatId === 'function' ? getActiveChatId() : '');
    const __totCnt = Number((window.__tsbChatTotalCount && window.__tsbChatTotalCount[__actChatKey]) || 0);
    const statusText = (__totCnt > tgMasterItems.length)
      ? `Total: ${__totCnt} messages • Loaded ${tgMasterItems.length}, showing ${list.length}${qNote}.`
      : `Loaded ${tgMasterItems.length} message(s), showing ${list.length}${qNote}.`;
    if (statusLine) statusLine.textContent = statusText;
    const box5Status = document.getElementById('tsb-box5-status');
    if (box5Status) box5Status.textContent = statusText;

    renderFeedView(force);
  }
  window.TSBRefreshFeed = () => applyLiveFilterSortAndRender(true);

  function getVisibleMessageIds() {
    const feed = document.getElementById('channel-items');
    if (!feed) return [];
    return Array.from(feed.querySelectorAll('.tg-msg-row')).map(r => Number(r.dataset.messageId));
  }

  function applyExplorerClick(clickedId, { shiftKey, ctrlKey }) {
    const vis = getVisibleMessageIds();
    if (!vis.length) return;

    if (shiftKey && selState.anchorId && vis.includes(selState.anchorId)) {
      const idxA = vis.indexOf(selState.anchorId);
      const idxB = vis.indexOf(clickedId);
      if (idxA >= 0 && idxB >= 0) {
        const step = idxA <= idxB ? 1 : -1;
        const range = [];
        for (let i = idxA; ; i += step) {
          range.push(vis[i]);
          if (i === idxB) break;
        }
        if (ctrlKey) {
          const existing = new Set(selState.orderedIds);
          for (const id of range) {
            if (!existing.has(id)) { selState.orderedIds.push(id); existing.add(id); }
          }
        } else {
          selState.orderedIds = range;
        }
        selState.focusId = clickedId;
      }
    } else if (ctrlKey) {
      const idx = selState.orderedIds.indexOf(clickedId);
      if (idx >= 0) selState.orderedIds.splice(idx, 1);
      else selState.orderedIds.push(clickedId);
      selState.anchorId = clickedId;
      selState.focusId = clickedId;
    } else {
      selState.orderedIds = [clickedId];
      selState.anchorId = clickedId;
      selState.focusId = clickedId;
    }
    syncSelectionUI();
  }

  let __tsbLastInspectorKey = '';
  const __tsbFailedThumbUrls = new Set();

  function updateSelectionHeaderBar() {
    const hdr = document.getElementById('tsb-tg-chat-hdr');
    const cnt = selState.orderedIds.length;
    if (!hdr) return;
    hdr.classList.toggle('tsb-sel-active', cnt > 0);
    const fwdCnt = document.getElementById('tsb-sel-fwd-cnt');
    const delCnt = document.getElementById('tsb-sel-del-cnt');
    if (fwdCnt) fwdCnt.textContent = String(cnt);
    if (delCnt) delCnt.textContent = String(cnt);
  }

  function clearAllSelection() {
    selState.orderedIds = [];
    selState.anchorId = 0;
    selState.focusId = 0;
    syncSelectionUI();
  }

  function syncSelectionUI(opts) {
    const feed = document.getElementById('channel-items');
    if (!feed) return;
    const selCount = selState.orderedIds.length;
    const isMulti = selCount > 1;
    feed.classList.toggle('tsb-has-selection', selCount > 0);
    const orderMap = new Map();
    selState.orderedIds.forEach((id, i) => orderMap.set(id, i + 1));

    feed.querySelectorAll('.tg-msg-row').forEach(row => {
      const id = Number(row.dataset.messageId);
      const ord = orderMap.get(id) || 0;
      row.classList.toggle('selected', ord > 0);
      row.classList.toggle('multi', ord > 0 && isMulti);
      row.classList.toggle('focused', id === selState.focusId);
      const badge = row.querySelector('.tg-order-badge');
      if (badge) badge.textContent = ord > 0 ? String(ord) : '';
    });

    updateSelectionHeaderBar();
    // v4.37.0 Fix: Never re-render inspector innerHTML (which re-fetches 404 thumbnails!) on every mousemove while dragging
    if (!(opts && opts.skipInspector) && !window.__tsbIsMarqueeDragging) {
      updateInspectorPanel();
    }
    updateToolbarButtons();
  }

  function updateInspectorPanel() {
    const insp = document.getElementById('channel-inspector');
    if (!insp) return;
    const activeId = selState.focusId || (selState.orderedIds.length ? selState.orderedIds[selState.orderedIds.length - 1] : 0);
    const selCount = selState.orderedIds.length;
    const key = `${activeId}:${selCount}:${selState.orderedIds.slice(0, 8).join(',')}`;
    if (key === __tsbLastInspectorKey) return;
    __tsbLastInspectorKey = key;
    const it = tgItemCache.get(activeId);
    if (!it) {
      insp.innerHTML = '<div style="color:#8ea6cb;padding:12px;">Select a message to view its properties.</div>';
      return;
    }
    const caption = (it.text && it.text.trim()) ? it.text : (it.file_name || '');
    const showThumb = !!(it.thumbnail_url && !__tsbFailedThumbUrls.has(it.thumbnail_url));
    insp.innerHTML = `
      <div style="padding:10px 12px;display:flex;flex-direction:column;gap:8px;">
        <div style="font-size:14px;font-weight:700;color:#fff;display:flex;justify-content:space-between;align-items:center;">
          <span>Message Properties</span>
          ${selCount > 1 ? `<span class="tg-pill" style="background:rgba(233,69,96,0.22);color:#ff7a92;">${selCount} selected (ordered)</span>` : ''}
        </div>
        ${showThumb ? `<img src="${escHtml(it.thumbnail_url)}" onerror="this.style.display='none';window.__tsbMarkFailedThumb&&window.__tsbMarkFailedThumb(this.getAttribute('src'));" style="width:100%;max-height:160px;object-fit:cover;border-radius:8px;background:#070c18;" alt="" />` : ''}
        <div><div style="font-size:11px;color:#7f9bc4;">Caption</div><div style="font-size:13px;color:#eef4ff;word-break:break-word;">${escHtml(caption)}</div></div>
        <div><div style="font-size:11px;color:#7f9bc4;">Message ID</div><div style="font-size:12.5px;color:#eef4ff;">#${it.message_id}</div></div>
        <div><div style="font-size:11px;color:#7f9bc4;">Date</div><div style="font-size:12.5px;color:#eef4ff;">${escHtml(fmtFullDate((it.date_unix || it.date || 0)))}</div></div>
        ${it.file_name ? `<div><div style="font-size:11px;color:#7f9bc4;">File Name</div><div style="font-size:12.5px;color:#eef4ff;word-break:break-all;">${escHtml(it.file_name)}</div></div>` : ''}
        ${it.mime_type ? `<div><div style="font-size:11px;color:#7f9bc4;">Type</div><div style="font-size:12.5px;color:#eef4ff;">${escHtml(it.mime_type)}</div></div>` : ''}
        ${(it.file_size || it.size || 0) ? `<div><div style="font-size:11px;color:#7f9bc4;">Size</div><div style="font-size:12.5px;color:#eef4ff;">${fmtBytes((it.file_size || it.size || 0))}</div></div>` : ''}
        ${selCount > 1 ? `
          <div style="margin-top:4px;padding:8px;background:rgba(100,181,246,0.08);border:1px solid rgba(100,181,246,0.22);border-radius:8px;">
            <div style="font-size:11px;font-weight:700;color:#64b5f6;margin-bottom:4px;">Selection Order (${selCount} items)</div>
            <div style="font-size:11.5px;color:#cbd5e1;max-height:110px;overflow-y:auto;">
              ${selState.orderedIds.map((id, idx) => {
                const m = tgItemCache.get(id);
                const lbl = m ? ((m.text || m.file_name || ('#' + id)).slice(0, 42)) : ('#' + id);
                return `<div><strong>${idx + 1}.</strong> ${escHtml(lbl)}</div>`;
              }).join('')}
            </div>
          </div>` : ''}
      </div>
    `;
  }

  // Issue #29: Sanitize message caption for media player playlist display names (strip t.me links + control chars)
  function sanitizePlaylistTitleJs(caption, fallbackName) {
    const cleanOne = (raw) => {
      let s = String(raw || '');
      s = s.replace(/(?:https?:\/\/)?(?:www\.)?(?:t\.me|telegram\.me|telegram\.dog)\/[^\s<>()\[\]"']*/gi, ' ');
      s = s.replace(/\(\s*\)|\[\s*\]/g, ' ');
      s = s.replace(/[\x00-\x1F\x7F]+/g, ' ').replace(/\s+/g, ' ').trim();
      s = s.replace(/^[\s|,:-]+|[\s|:-]+$/g, '').trim();
      return s.slice(0, 220);
    };
    const c = cleanOne(caption);
    if (c) return c;
    const f = cleanOne(fallbackName);
    return f || 'Stream';
  }
  window.__tsbSanitizePlaylistTitle = sanitizePlaylistTitleJs;

  // Issue #28: In-App WebView2 HTML5 Video/Audio Player Modal (0 open TCP ports, fixes ERR_NAME_NOT_RESOLVED on tsb.app.internal)
  function ensureInAppPlayerModal() {
    let bg = document.getElementById('tsb-player-modal-bg');
    if (bg) return bg;
    if (!document.getElementById('tsb-player-modal-css')) {
      const st = document.createElement('style');
      st.id = 'tsb-player-modal-css';
      st.textContent = `
        #tsb-player-modal-bg {
          position: fixed; inset: 0; z-index: 99990;
          background: rgba(7, 11, 22, 0.86); backdrop-filter: blur(8px);
          display: none; align-items: center; justify-content: center; padding: 20px;
        }
        #tsb-player-modal-bg.open { display: flex; }
        .tsb-player-card {
          width: min(960px, 94vw); max-height: 92vh;
          background: linear-gradient(160deg, #10192d 0%, #0b1222 100%);
          border: 1px solid rgba(225, 29, 72, 0.42); border-radius: 16px;
          box-shadow: 0 24px 64px rgba(0,0,0,0.65);
          display: flex; flex-direction: column; overflow: hidden; color: #e2e8f0;
        }
        .tsb-player-hdr {
          display: flex; align-items: center; justify-content: space-between; gap: 12px;
          padding: 12px 16px; border-bottom: 1px solid rgba(148,163,184,0.16);
          background: rgba(15, 23, 42, 0.8);
        }
        .tsb-player-title-wrap { min-width: 0; flex: 1; }
        .tsb-player-title { font-size: 14px; font-weight: 700; color: #f8fafc; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
        .tsb-player-sub { font-size: 11.5px; color: #94a3b8; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; margin-top: 2px; }
        .tsb-player-stage {
          background: #020617; display: flex; align-items: center; justify-content: center;
          min-height: 280px; max-height: 68vh; position: relative;
        }
        .tsb-player-stage video { width: 100%; max-height: 68vh; background: #000; outline: none; }
        .tsb-player-stage audio { width: 88%; margin: 48px 0; }
        .tsb-player-ftr {
          display: flex; align-items: center; justify-content: space-between; flex-wrap: wrap; gap: 10px;
          padding: 10px 16px; border-top: 1px solid rgba(148,163,184,0.16);
          background: rgba(15, 23, 42, 0.85); font-size: 12px;
        }
        .tsb-player-actions { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
        .tsb-player-btn {
          background: #1e293b; color: #e2e8f0; border: 1px solid rgba(148,163,184,0.28);
          border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 600; cursor: pointer;
        }
        .tsb-player-btn:hover { background: #334155; color: #fff; }
        .tsb-player-btn.accent { background: #e11d48; border-color: #f43f5e; color: #fff; }
        .tsb-player-btn.accent:hover { background: #be123c; }
      `;
      document.head.appendChild(st);
    }
    bg = document.createElement('div');
    bg.id = 'tsb-player-modal-bg';
    bg.setAttribute('role', 'dialog');
    bg.setAttribute('aria-modal', 'true');
    bg.innerHTML = `
      <div class="tsb-player-card">
        <div class="tsb-player-hdr">
          <div class="tsb-player-title-wrap">
            <div class="tsb-player-title" id="tsb-player-title">Media Player</div>
            <div class="tsb-player-sub" id="tsb-player-sub"></div>
          </div>
          <button type="button" class="tsb-player-btn" id="tsb-player-close" title="Close (Esc)">✕</button>
        </div>
        <div class="tsb-player-stage" id="tsb-player-stage"></div>
        <div class="tsb-player-ftr">
          <span id="tsb-player-status" style="color:#93c5fd;">Streaming in-app via Zero-Port Secure IPC</span>
          <div class="tsb-player-actions">
            <button type="button" class="tsb-player-btn" id="tsb-player-copy-url">Copy External Stream URL</button>
            <button type="button" class="tsb-player-btn accent" id="tsb-player-dl">Download</button>
          </div>
        </div>
      </div>
    `;
    document.body.appendChild(bg);
    const closePlayer = () => {
      bg.classList.remove('open');
      const stg = document.getElementById('tsb-player-stage');
      if (stg) {
        const m = stg.querySelector('video, audio');
        if (m) { try { m.pause(); m.removeAttribute('src'); m.load(); } catch (_) {} }
        stg.innerHTML = '';
      }
    };
    bg.closePlayer = closePlayer;
    bg.addEventListener('click', (e) => { if (e.target === bg) closePlayer(); });
    bg.querySelector('#tsb-player-close').addEventListener('click', closePlayer);
    return bg;
  }

  async function openInAppMediaPlayer(it) {
    if (!it || !it.stream_url) return;
    const bg = ensureInAppPlayerModal();
    const titleEl = bg.querySelector('#tsb-player-title');
    const subEl = bg.querySelector('#tsb-player-sub');
    const stage = bg.querySelector('#tsb-player-stage');
    const stEl = bg.querySelector('#tsb-player-status');
    const copyBtn = bg.querySelector('#tsb-player-copy-url');
    const dlBtn = bg.querySelector('#tsb-player-dl');

    const cleanTitle = sanitizePlaylistTitleJs(it.text || it.caption || '', it.file_name || ('Message #' + it.message_id));
    if (titleEl) titleEl.textContent = cleanTitle;
    if (subEl) subEl.textContent = [it.file_name || '', it.file_size ? fmtBytesHuman(it.file_size) : ''].filter(Boolean).join(' · ');

    const isImage = /\.(jpe?g|png|webp|gif|bmp|avif)$/i.test(it.file_name || '') || (it.media_type === 'photo');
    const isAudio = !isImage && (/\.(mp3|flac|ogg|wav|m4a|aac|opus)$/i.test(it.file_name || '') || (it.media_type === 'audio'));
    stage.innerHTML = '';
    if (isImage) {
      const imgEl = document.createElement('img');
      imgEl.id = 'tsb-player-image';
      imgEl.alt = cleanTitle;
      imgEl.src = it.stream_url;
      imgEl.style.cssText = 'max-width:100%;max-height:72vh;object-fit:contain;border-radius:8px;cursor:zoom-in;transition:transform 0.18s ease;';
      let zoomed = false;
      imgEl.addEventListener('click', () => {
        zoomed = !zoomed;
        imgEl.style.transform = zoomed ? 'scale(1.85)' : 'scale(1)';
        imgEl.style.cursor = zoomed ? 'zoom-out' : 'zoom-in';
      });
      imgEl.addEventListener('load', () => {
        if (stEl) stEl.textContent = `🖼 Image preview (${imgEl.naturalWidth}×${imgEl.naturalHeight}) — click image to zoom`;
      });
      imgEl.addEventListener('error', () => {
        if (stEl) stEl.textContent = '⚠ Could not load image preview — use Download to save locally.';
      });
      stage.appendChild(imgEl);
    } else {
      const mediaEl = document.createElement(isAudio ? 'audio' : 'video');
      mediaEl.id = 'tsb-player-media';
      mediaEl.controls = true;
      mediaEl.autoplay = true;
      mediaEl.preload = 'metadata';
      if (!isAudio) mediaEl.playsInline = true;
      mediaEl.src = it.stream_url;
      mediaEl.addEventListener('error', () => {
        if (stEl) stEl.textContent = '⚠ Codec unsupported in built-in player — enable Local Streaming Server to play in VLC / MPV.';
      });
      mediaEl.addEventListener('loadedmetadata', () => {
        const pl = window.__tsbInAppPlaylist;
        const plNote = (pl && pl.items && pl.items.length > 1) ? ` • Playlist ${pl.index + 1}/${pl.items.length}` : '';
        if (stEl) stEl.textContent = '▶ Playing in-app via Zero-Port Secure IPC (HTTP 206 Range Seek enabled)' + plNote;
      });
      mediaEl.addEventListener('ended', () => {
        const pl = window.__tsbInAppPlaylist;
        if (pl && pl.items && pl.index + 1 < pl.items.length) {
          pl.index += 1;
          openInAppMediaPlayer(pl.items[pl.index]);
        }
      });
      stage.appendChild(mediaEl);
    }
    // Render Prev / Next playlist controls if playing an in-app playlist
    let plNav = bg.querySelector('#tsb-player-pl-nav');
    const plState = window.__tsbInAppPlaylist;
    if (plState && plState.items && plState.items.length > 1) {
      if (!plNav) {
        plNav = document.createElement('div');
        plNav.id = 'tsb-player-pl-nav';
        plNav.style.cssText = 'display:flex;align-items:center;justify-content:center;gap:10px;padding:6px 0 2px;';
        stage.parentElement && stage.parentElement.insertBefore(plNav, stage.nextSibling);
      }
      plNav.innerHTML = `<button type="button" class="tsb-btn-sec" id="tsb-pl-prev" ${plState.index <= 0 ? 'disabled' : ''}>⏮ Prev</button>` +
        `<span style="font-size:12px;color:#93aed4;font-variant-numeric:tabular-nums;">Track ${plState.index + 1} / ${plState.items.length}</span>` +
        `<button type="button" class="tsb-btn-sec" id="tsb-pl-next" ${plState.index + 1 >= plState.items.length ? 'disabled' : ''}>Next ⏭</button>`;
      const prevBtn = plNav.querySelector('#tsb-pl-prev');
      const nextBtn = plNav.querySelector('#tsb-pl-next');
      if (prevBtn) prevBtn.onclick = () => { if (plState.index > 0) { plState.index--; openInAppMediaPlayer(plState.items[plState.index]); } };
      if (nextBtn) nextBtn.onclick = () => { if (plState.index + 1 < plState.items.length) { plState.index++; openInAppMediaPlayer(plState.items[plState.index]); } };
    } else if (plNav) {
      plNav.remove();
    }

    if (dlBtn) {
      dlBtn.onclick = () => {
        if (!it.download_url) return;
        const a = document.createElement('a');
        a.href = it.download_url;
        a.download = it.file_name || ('file_' + it.message_id);
        document.body.appendChild(a);
        a.click();
        a.remove();
      };
    }
    if (copyBtn) {
      copyBtn.onclick = async () => {
        try {
          const sr = await _origFetch('/api/local-server/status');
          const sd = sr.ok ? await sr.json() : {};
          const port = sd.local_server_port || 8080;
          const relPath = it.stream_url.startsWith('http') ? new URL(it.stream_url).pathname : it.stream_url;
          const extUrl = `http://127.0.0.1:${port}${relPath}`;
          await navigator.clipboard.writeText(extUrl).catch(() => {});
          if (sd.local_server_running) {
            showTgToast('✓ Copied external player URL (open in VLC / MPV / MPC-HC)');
          } else {
            showTgToast('✓ Copied URL — turn ON Local Streaming Server in Settings to play in external VLC/MPV', 5500);
          }
        } catch (_) {
          showTgToast('Could not copy external stream URL');
        }
      };
    }
    bg.classList.add('open');
  }
  window.__tsbOpenInAppMediaPlayer = openInAppMediaPlayer;

  async function buildOrderedPlaylistAndOpen(action) {
    const items = selState.orderedIds
      .map(id => tgItemCache.get(id))
      .filter(it => it && it.stream_url);
    if (!items.length) return;
    if (action === 'play' && items.length === 1) {
      openInAppMediaPlayer(items[0]);
      return;
    }
    const entries = items.map(it => ({
      title: sanitizePlaylistTitleJs(it.text || it.caption || '', it.file_name || ''),
      caption: (it.text || it.caption || '').trim(),
      file_name: it.file_name || '',
      url: new URL(it.stream_url, window.location.origin).toString()
    }));
    const r = await _origFetch('/api/channel-browser/playlist', {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ entries })
    });
    if (r.ok) {
      const data = await r.json();
      const plUrl = data.playlist_url || data.url || '';
      if (plUrl) {
        ensureLivestreamModal();
        const inp = document.getElementById('tsb-live-url-input');
        const st = document.getElementById('tsb-live-status');
        if (inp) inp.value = plUrl;
        if (st) {
          st.textContent = data.local_server_running
            ? `✓ ${entries.length} item(s) ready — paste into VLC, MPC-HC, or MPV.`
            : `✓ ${entries.length} item(s) saved (${data.filename}). Enable Local Streaming Server in Settings to stream in VLC/MPC-HC/MPV.`;
        }
        document.getElementById('tsb-live-modal-bg')?.classList.add('open');
      }
    }
  }

  function updateToolbarButtons() {
    const hasSel = selState.orderedIds.length > 0;
    const tb = document.querySelector('.tsb-toolbar-inline') || document;
    const tbBtns = Array.from(tb.querySelectorAll('button'));
    const playBtn = tbBtns.find(b => b.textContent.trim().endsWith('Play'));
    const plBtn   = tbBtns.find(b => b.textContent.includes('Playlist'));
    const liveBtn = tbBtns.find(b => b.textContent.includes('Livestream'));
    const selAllBtn = tbBtns.find(b => b.textContent.includes('Select all'));

    if (liveBtn) liveBtn.classList.toggle('tsb-btn-live-on', hasSel);
    if (plBtn)   plBtn.classList.toggle('tsb-btn-pl-on', hasSel);
    if (playBtn) playBtn.classList.toggle('tsb-btn-play-on', hasSel);

    [playBtn, plBtn, liveBtn].forEach(b => {
      if (!b) return;
      b.disabled = !hasSel;
      if (!b.dataset.tsbOrderedBound) {
        b.dataset.tsbOrderedBound = '1';
        b.addEventListener('click', (ev) => {
          if (selState.orderedIds.length > 0) {
            ev.stopImmediatePropagation();
            ev.preventDefault();
            buildOrderedPlaylistAndOpen(b === playBtn ? 'play' : 'playlist');
          }
        }, true);
      }
    });
    if (selAllBtn && !selAllBtn.dataset.tsbSelAllBound) {
      selAllBtn.dataset.tsbSelAllBound = '1';
      selAllBtn.addEventListener('click', (ev) => {
        ev.stopImmediatePropagation();
        ev.preventDefault();
        const vis = getVisibleMessageIds();
        if (selState.orderedIds.length === vis.length) {
          selState.orderedIds = []; selState.anchorId = 0; selState.focusId = 0;
        } else {
          selState.orderedIds = vis.slice();
          selState.anchorId = selState.orderedIds[0] || 0;
          selState.focusId = selState.orderedIds[selState.orderedIds.length - 1] || 0;
        }
        syncSelectionUI();
      }, true);
    }
  }

  // Handle all card & context menu actions with 1:1 Telegram Desktop mechanisms
  async function handleCardAction(act, it) {
    if (act === 'open' || act === 'play') {
      if (it.stream_url) {
        openInAppMediaPlayer(it);
      }
      return;
    }
    if (act === 'download') {
      if (it.download_url) {
        const a = document.createElement('a');
        a.href = it.download_url;
        a.download = it.file_name || ('file_' + it.message_id);
        document.body.appendChild(a);
        a.click();
        a.remove();
        showTgToast('Starting download: ' + (it.file_name || ('#' + it.message_id)));
      }
      return;
    }
    if (act === 'reply') {
      activateMainComposeMode('reply', it);
      return;
    }
    if (act === 'comment') {
      openTelegramCommentsView(it);
      return;
    }
    if (act === 'edit') {
      activateMainComposeMode('edit', it);
      return;
    }
    if (act === 'pin') {
      openPinMessageBox(it);
      return;
    }
    if (act === 'forward') {
      openForwardShareBox([it]);
      return;
    }
    if (act === 'delete') {
      openDeleteMessagesBox([it]);
      return;
    }
  }

  // v4.31.0 Point 5: Windows File Explorer + Telegram Desktop Rubber-Band Marquee Drag Selection
  function installMarqueeDrag(feed) {
    if (feed.dataset.tsbMarqueeBound) return;
    feed.dataset.tsbMarqueeBound = '1';

    // Block native HTML5 image/element ghost-dragging inside feed so mousemove is never hijacked
    feed.addEventListener('dragstart', (e) => {
      if (!e.target.closest('input, textarea')) e.preventDefault();
    });

    const START_DRAG_DIST = 5;
    let active = false;
    let dragging = false;
    let pressClientX = 0, pressClientY = 0;
    let startContentX = 0, startContentY = 0;
    let lastClientX = 0, lastClientY = 0;
    let additiveMode = false;
    let startedOnEmpty = false;
    let pressIdx = -1;
    let pressMsgId = 0;
    let baseSelection = [];
    let baseSelectedSet = new Set();
    let dragSelectAction = null; // 'selecting' | 'deselecting'
    let autoScrollRaf = 0;
    let boxEl = null;

    window.__tsbMarkFailedThumb = (u) => { if (u) __tsbFailedThumbUrls.add(u); };

    function ensureBox() {
      if (!boxEl || !document.body.contains(boxEl)) {
        boxEl = document.querySelector('body > .tg-marquee-box');
        if (!boxEl) {
          boxEl = document.createElement('div');
          boxEl.className = 'tg-marquee-box';
          boxEl.style.display = 'none';
          document.body.appendChild(boxEl);
        }
      }
      return boxEl;
    }

    function hideBox() {
      if (boxEl) boxEl.style.display = 'none';
    }

    function getRows() {
      return Array.from(feed.querySelectorAll('.tg-msg-row[data-message-id]'));
    }

    function updateMarqueeSelection(clientX, clientY) {
      const rows = getRows();
      const feedRect = feed.getBoundingClientRect();
      // Clamp cursor to feed viewport so marquee NEVER inflates feed.scrollHeight or triggers bounce!
      const clampedX = Math.max(feedRect.left, Math.min(feedRect.right, clientX));
      const clampedY = Math.max(feedRect.top, Math.min(feedRect.bottom, clientY));
      const curContentX = (clampedX - feedRect.left) + feed.scrollLeft;
      const curContentY = (clampedY - feedRect.top) + feed.scrollTop;

      const startVpX = feedRect.left + (startContentX - feed.scrollLeft);
      const startVpY = feedRect.top + (startContentY - feed.scrollTop);
      const vLeft = Math.max(feedRect.left, Math.min(startVpX, clampedX));
      const vRight = Math.min(feedRect.right, Math.max(startVpX, clampedX));
      const vTop = Math.max(feedRect.top, Math.min(startVpY, clampedY));
      const vBottom = Math.min(feedRect.bottom, Math.max(startVpY, clampedY));

      const b = ensureBox();
      b.style.display = 'block';
      b.style.left = vLeft + 'px';
      b.style.top = vTop + 'px';
      b.style.width = Math.max(2, vRight - vLeft) + 'px';
      b.style.height = Math.max(2, vBottom - vTop) + 'px';

      if (!rows.length) return;

      const mLeft = Math.min(startVpX, clampedX);
      const mRight = Math.max(startVpX, clampedX);
      const mTop = Math.min(startVpY, clampedY);
      const mBottom = Math.max(startVpY, clampedY);
      const draggingUp = curContentY < startContentY;

      const hitIds = [];
      for (let i = 0; i < rows.length; i++) {
        const row = rows[i];
        const r = row.getBoundingClientRect();
        const yOverlap = (r.bottom >= mTop && r.top <= mBottom);
        if (!yOverlap) continue;
        const isGrid = feed.classList.contains('view-large-icons') ||
                       feed.classList.contains('view-small-icons') ||
                       feed.classList.contains('view-thumbnails') ||
                       feed.classList.contains('view-tiles');
        const xOverlap = !isGrid || (r.right >= mLeft && r.left <= mRight);
        if (xOverlap) {
          const mid = Number(row.dataset.messageId || 0);
          if (mid) hitIds.push(mid);
        }
      }
      if (draggingUp) hitIds.reverse();
      const hitSet = new Set(hitIds);

      if (!dragSelectAction) {
        if (!startedOnEmpty && additiveMode && pressMsgId && baseSelectedSet.has(pressMsgId)) {
          dragSelectAction = 'deselecting';
        } else {
          dragSelectAction = 'selecting';
        }
      }

      let nextOrdered;
      if (additiveMode) {
        if (dragSelectAction === 'selecting') {
          nextOrdered = baseSelection.slice();
          const seen = new Set(nextOrdered);
          for (const id of hitIds) {
            if (!seen.has(id)) { nextOrdered.push(id); seen.add(id); }
          }
        } else {
          nextOrdered = baseSelection.filter(id => !hitSet.has(id));
        }
      } else {
        nextOrdered = hitIds.slice();
      }

      selState.orderedIds = nextOrdered;
      if (hitIds.length) {
        selState.anchorId = pressMsgId || hitIds[0];
        selState.focusId = hitIds[hitIds.length - 1];
      }
      syncSelectionUI({ skipInspector: true });
    }

    function runAutoScroll() {
      if (!active || !dragging) { autoScrollRaf = 0; return; }
      const rect = feed.getBoundingClientRect();
      const edge = 36;
      let delta = 0;
      if (lastClientY < rect.top + edge) {
        delta = -Math.min(18, Math.max(3, Math.round(((rect.top + edge) - lastClientY) * 0.30)));
      } else if (lastClientY > rect.bottom - edge) {
        delta = Math.min(18, Math.max(3, Math.round((lastClientY - (rect.bottom - edge)) * 0.30)));
      }
      if (delta !== 0) {
        const maxScroll = Math.max(0, feed.scrollHeight - feed.clientHeight);
        const before = feed.scrollTop;
        const target = Math.max(0, Math.min(maxScroll, before + delta));
        if (target !== before) {
          feed.scrollTop = target;
          updateMarqueeSelection(lastClientX, lastClientY);
        }
      }
      autoScrollRaf = requestAnimationFrame(runAutoScroll);
    }

    feed.addEventListener('mousedown', (e) => {
      if (e.button !== 0) return;
      if (e.target.closest('button, a, input, textarea, select, .tg-hashtag, .tg-mention, .tg-play-ov, .tg-act-btn, .tsb-ctx-btn')) return;

      const rows = getRows();
      if (!rows.length) return;

      const feedRect = feed.getBoundingClientRect();
      const hitRow = e.target.closest('.tg-msg-row[data-message-id]');
      startedOnEmpty = !hitRow;
      pressIdx = hitRow ? rows.indexOf(hitRow) : -1;
      pressMsgId = hitRow ? Number(hitRow.dataset.messageId || 0) : 0;
      pressClientX = e.clientX;
      pressClientY = e.clientY;
      startContentX = (e.clientX - feedRect.left) + feed.scrollLeft;
      startContentY = (e.clientY - feedRect.top) + feed.scrollTop;
      lastClientX = e.clientX;
      lastClientY = e.clientY;
      additiveMode = !!(e.ctrlKey || e.metaKey || e.shiftKey || window.__tsbMultiDragMode);
      baseSelection = selState.orderedIds.slice();
      baseSelectedSet = new Set(baseSelection);
      dragSelectAction = null;
      active = true;
      dragging = false;

      e.preventDefault();

      const onMove = (mv) => {
        if (!active) return;
        lastClientX = mv.clientX;
        lastClientY = mv.clientY;
        const dist = Math.hypot(mv.clientX - pressClientX, mv.clientY - pressClientY);
        if (!dragging) {
          if (dist < START_DRAG_DIST) return;
          dragging = true;
          window.__tsbIsMarqueeDragging = true;
          __tsbAtBottomPinned = false;
          document.body.classList.add('tsb-drag-selecting');
          try { window.getSelection()?.removeAllRanges(); } catch (_) {}
          if (!autoScrollRaf) autoScrollRaf = requestAnimationFrame(runAutoScroll);
        }
        mv.preventDefault();
        updateMarqueeSelection(mv.clientX, mv.clientY);
      };

      const onUp = () => {
        window.removeEventListener('mousemove', onMove);
        window.removeEventListener('mouseup', onUp);
        if (autoScrollRaf) { cancelAnimationFrame(autoScrollRaf); autoScrollRaf = 0; }
        hideBox();
        window.__tsbIsMarqueeDragging = false;
        document.body.classList.remove('tsb-drag-selecting');
        const wasDragging = dragging;
        active = false;
        dragging = false;
        dragSelectAction = null;
        if (wasDragging) {
          updateInspectorPanel();
          feed.dataset.tsbSuppressClick = '1';
          setTimeout(() => { delete feed.dataset.tsbSuppressClick; }, 100);
          try {
            fetch('/api/ui-event', {
              method: 'POST',
              headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify({
                timestamp: new Date().toISOString(),
                eventType: 'marquee_select',
                page: location.hash || '#channel',
                payload: { selectedCount: selState.orderedIds.length }
              })
            }).catch(() => {});
          } catch (_) {}
        }
      };

      window.addEventListener('mousemove', onMove);
      window.addEventListener('mouseup', onUp);
    });
  }

  let rendering = false;
  function renderFeedView(force, opts) {
    if (rendering) return;
    const feed = document.getElementById('channel-items');
    if (!feed) return;
    if (!force && feed.querySelector('.tg-msg-row')) return;
    if (!tgVisibleItems.length && tgMasterItems.length === 0) return;

    rendering = true;
    try {
      const curChatIdStr = String(getActiveChatId() || '');
      const sameChat = (__tsbRenderedChatId === curChatIdStr && curChatIdStr !== '');
      const sameMode = (__tsbRenderedMode === viewPrefs.mode);
      const prevScrollHeight = feed.scrollHeight;
      const prevScrollTop = feed.scrollTop;
      const existingRowMap = new Map();
      if (sameChat && sameMode) {
        feed.querySelectorAll('.tg-msg-row[data-message-id]').forEach(r => {
          existingRowMap.set(r.dataset.messageId, r);
        });
      }
      installMarqueeDrag(feed);
      feed.className = feed.className.replace(/\bview-[a-z-]+\b/g, '').trim();
      feed.classList.add('view-' + viewPrefs.mode);

      if (!tgVisibleItems.length) {
        feed.innerHTML = '<div class="empty-state" style="grid-column:1/-1;padding:32px;text-align:center;color:#8ea6cb;"><h3>No matching messages</h3><p>Clear your search query or adjust the filter box.</p></div>';
        syncSelectionUI();
        return;
      }

      const channelTitle = getActiveChannelTitle();
      const frag = document.createDocumentFragment();

      if (viewPrefs.mode === 'details') {
        const dh = document.createElement('div');
        dh.className = 'tg-details-hdr';
        dh.innerHTML = '<span>Name / Caption</span><span>Type</span><span>Size</span><span>Date</span><span style="text-align:right;">Actions</span>';
        frag.appendChild(dh);
      }

      let lastGroupKey = '';
      for (const it of tgVisibleItems) {
        let gKey = '';
        if (viewPrefs.groupBy === 'date') gKey = ((it.date_unix || it.date) ? new Date((it.date_unix || it.date) * 1000).toLocaleDateString(undefined, { month: 'short', day: 'numeric', year: 'numeric' }) : '--');
        else if (viewPrefs.groupBy === 'type') gKey = classifyItemType(it);
        if (gKey && gKey !== lastGroupKey && viewPrefs.mode !== 'details') {
          lastGroupKey = gKey;
          const sep = document.createElement('div');
          sep.className = 'tg-date-sep';
          sep.innerHTML = `<span>${escHtml(gKey)}</span>`;
          frag.appendChild(sep);
        }

        const midKey = String(it.message_id);
        const rxSig = Array.isArray(it.reactions) ? it.reactions.map(r => r.emoji + r.count).join(',') : '';
        const rmSig = (it.rich_message && Array.isArray(it.rich_message.blocks)) ? ('rm:' + it.rich_message.blocks.length) : '';
        const rowSig = `${it.text || ''}|${it.edit_date || 0}|${it.reply_count || 0}|${it.views || 0}|${rxSig}|${it.file_name || ''}|${it.file_size || 0}|${it.duration || 0}|${it.mime_type || ''}|th:${it.has_thumbnail === false ? 0 : 1}|rev:${it._syncRev || 0}|${rmSig}|r:${it.reply_to_message_id || 0}:${it.reply_to_preview || ''}`;
        const cachedRow = existingRowMap.get(midKey);
        if (cachedRow && cachedRow.dataset.tsbSig === rowSig) {
          frag.appendChild(cachedRow);
          continue;
        }
        const row = document.createElement('div');
        row.className = 'tg-msg-row';
        row.dataset.messageId = midKey;
        row.dataset.chatId = String(it.chat_id);
        row.dataset.tsbSig = rowSig;

        const ordBadge = document.createElement('span');
        ordBadge.className = 'tg-order-badge';
        row.appendChild(ordBadge);

        const captionText = (it.text && it.text.trim()) ? it.text : '';
        const viewsStr = fmtViews(it.views);

        // Full 6 original Go TSB buttons (NO text Play button — Play lives on thumbnail!)
        const actionsHtml = `
          <div class="tg-actions">
            ${it.stream_url ? '<button type="button" class="tg-act-btn" data-act="open">Open</button>' : ''}
            ${it.download_url ? '<button type="button" class="tg-act-btn dl" data-act="download">Download</button>' : ''}
            <button type="button" class="tg-act-btn" data-act="comment">Comment</button>
            <button type="button" class="tg-act-btn" data-act="reply">Reply</button>
            <button type="button" class="tg-act-btn" data-act="edit">Edit</button>
            <button type="button" class="tg-act-btn del" data-act="delete">Delete</button>
          </div>
        `;

        if (viewPrefs.mode === 'details') {
          row.innerHTML += `
            <div class="tg-caption" style="white-space:nowrap;overflow:hidden;text-overflow:ellipsis;">${captionText ? formatTelegramText(captionText, it.entities) : (it.file_name ? escHtml(it.file_name) : '')}</div>
            <div class="tg-det-cell">${escHtml(classifyItemType(it))}</div>
            <div class="tg-det-cell">${(it.file_size || it.size || 0) ? fmtBytes((it.file_size || it.size || 0)) : '--'}</div>
            <div class="tg-det-cell">${escHtml(((it.date_unix || it.date) ? new Date((it.date_unix || it.date) * 1000).toLocaleDateString(undefined, { month: 'short', day: 'numeric', year: 'numeric' }) : '--'))}</div>
            <div style="display:flex;justify-content:flex-end;">${actionsHtml}</div>
          `;
        } else {
          // 1:1 Telegram Desktop Vertical Media Bubble
          const itemKind = classifyItemType(it); // 'Video' | 'Image' | 'Audio' | 'Document' | 'Text'
          const isPhoto = itemKind === 'Image';
          const isVideo = itemKind === 'Video';
          const isDocOrAudio = !isPhoto && !isVideo && (it.has_media || !!it.file_name);
          const dur = fmtDuration(it.duration);
          const szBytes = it.file_size || it.size || 0;
          const szStr = szBytes ? fmtBytes(szBytes) : '';
          const fallbackUri = makeExtThumbDataUri(it);
          const rawTUrl = it.thumbnail_url || it.thumb_url || '';
          const thumbBust = it._syncRev || it.edit_date || 0;
          const tUrl = (rawTUrl && thumbBust)
            ? (rawTUrl + (rawTUrl.includes('?') ? '&' : '?') + 'v=' + encodeURIComponent(String(thumbBust)))
            : rawTUrl;
          const hasThumbFlag = (it.has_thumbnail !== false && it.has_thumb !== false);

          row.classList.add('tg-bubble-card');
          if (isPhoto) row.classList.add('is-photo');
          else if (isVideo) row.classList.add('is-video');
          else if (isDocOrAudio) row.classList.add('is-doc');
          else row.classList.add('is-text');

          const hdr = document.createElement('div');
          hdr.className = 'tg-bubble-sender';
          hdr.textContent = it.sender_name || channelTitle;
          row.appendChild(hdr);

          // v4.45.0 Bug 1 Fix: Render clickable Telegram reply-quote banner whenever message replies to another message
          const replyMid = Number(it.reply_to_message_id || 0);
          if (replyMid > 0) {
            const refItem = tgItemCache.get(replyMid) || (tgMasterItems || []).find(x => Number(x.message_id) === replyMid);
            const rAuthor = (refItem && refItem.sender_name) ? refItem.sender_name : channelTitle;
            const rSnippetRaw = (it.reply_to_preview && String(it.reply_to_preview).trim())
              || (refItem && ((refItem.text && refItem.text.trim()) || refItem.file_name || ''))
              || `Message #${replyMid}`;
            const rSnippet = String(rSnippetRaw).replace(/\s+/g, ' ').slice(0, 120);
            const rq = document.createElement('div');
            rq.className = 'tg-reply-quote';
            rq.dataset.replyToId = String(replyMid);
            rq.title = `Jump to replied message #${replyMid}`;
            rq.innerHTML = `<div class="tg-reply-quote-author">${escHtml(rAuthor)}</div><div class="tg-reply-quote-text">${escHtml(rSnippet)}</div>`;
            rq.addEventListener('click', (ev) => {
              ev.preventDefault();
              ev.stopPropagation();
              if (typeof window.__tsbJumpToMessageInstant === 'function') {
                window.__tsbJumpToMessageInstant(it.chat_id, replyMid);
              }
            });
            row.appendChild(rq);
          }

          if (isPhoto) {
            const mw = document.createElement('div');
            mw.className = 'tg-media-stage tg-media-photo';
            const img = document.createElement('img');
            img.className = 'tg-media-img';
            img.loading = 'lazy';
            img.decoding = 'async';
            img.alt = it.file_name || 'photo';
            img.src = (tUrl && hasThumbFlag) ? tUrl : fallbackUri;
            img.onerror = function() {
              if (this.dataset.tsbFallbackApplied) return;
              this.dataset.tsbFallbackApplied = '1';
              this.src = fallbackUri;
            };
            mw.appendChild(img);
            if (it.stream_url || it.download_url) {
              mw.style.cursor = 'pointer';
              mw.setAttribute('data-act', 'open');
              mw.title = 'Open photo';
            }
            row.appendChild(mw);
          } else if (isVideo) {
            const mw = document.createElement('div');
            mw.className = 'tg-media-stage tg-media-video';
            const img = document.createElement('img');
            img.className = 'tg-media-img';
            img.loading = 'lazy';
            img.decoding = 'async';
            img.alt = it.file_name || 'video';
            img.src = (tUrl && hasThumbFlag) ? tUrl : fallbackUri;
            img.onerror = function() {
              if (this.dataset.tsbFallbackApplied) return;
              this.dataset.tsbFallbackApplied = '1';
              this.src = fallbackUri;
            };
            mw.appendChild(img);
            if (dur || szStr) {
              const info = document.createElement('div');
              info.className = 'tg-vid-overlay-info';
              info.innerHTML = `
                ${it.download_url ? '<button type="button" class="tg-vid-dl-ico" data-act="download" title="Download">↓</button>' : ''}
                <div class="tg-vid-meta-lines">
                  ${dur ? `<div class="tg-vid-dur">${escHtml(dur)}</div>` : ''}
                  ${szStr ? `<div class="tg-vid-sz">${escHtml(szStr)}</div>` : ''}
                </div>
              `;
              mw.appendChild(info);
            }
            if (it.stream_url) {
              const pbtn = document.createElement('button');
              pbtn.type = 'button';
              pbtn.className = 'tg-play-ov tg-vid-play-center';
              pbtn.setAttribute('data-act', 'play');
              pbtn.title = 'Play stream';
              pbtn.innerHTML = `<span class="tg-play-circle">${SVG_PLAY}</span>`;
              mw.appendChild(pbtn);
            }
            row.appendChild(mw);
          } else if (isDocOrAudio) {
            const docRow = document.createElement('div');
            docRow.className = 'tg-doc-attach';
            docRow.innerHTML = `
              <button type="button" class="tg-doc-circle" data-act="${it.stream_url ? 'play' : 'download'}" title="${it.stream_url ? 'Play / Open' : 'Download'}">
                ${it.stream_url ? '▶' : '↓'}
              </button>
              <div class="tg-doc-meta">
                <div class="tg-doc-name">${escHtml(it.file_name || 'Attachment')}</div>
                <div class="tg-doc-sub">${escHtml([szStr, dur].filter(Boolean).join(' · ') || 'File')}</div>
              </div>
            `;
            row.appendChild(docRow);
          }

          const body = document.createElement('div');
          body.className = 'tg-bubble-body';
          const hasRichBlocks = !!(it.rich_message && Array.isArray(it.rich_message.blocks) && it.rich_message.blocks.length > 0);
          if (hasRichBlocks) row.style.maxWidth = '720px';
          const capHtml = hasRichBlocks
            ? renderTelegramPageBlocks(it.rich_message.blocks)
            : (captionText ? formatTelegramText(captionText, it.entities) : '');
          const editLabel = it.edit_date
            ? `edited on ${new Date(it.edit_date * 1000).toLocaleDateString()} at ${fmtTime(it.edit_date)}`
            : fmtTime((it.date_unix || it.date || 0));
          const rxList = Array.isArray(it.reactions) ? it.reactions : [];
          const rxHtml = rxList.length
            ? `<div class="tg-rx-row">${rxList.map(r => `<button type="button" class="tg-rx-chip" data-rx="${escHtml(r.emoji)}">${escHtml(r.emoji)} <span>${r.count}</span></button>`).join('')}</div>`
            : '';
          body.innerHTML = `
            ${capHtml ? `<div class="tg-caption">${capHtml}</div>` : ''}
            <div class="tg-bubble-foot">
              ${rxHtml}
              <div class="tg-meta-right">
                ${viewsStr ? `<span>👁 ${escHtml(viewsStr)}</span>` : ''}
                <span>${escHtml(editLabel)}</span>
              </div>
            </div>
            ${actionsHtml}
          `;
          row.appendChild(body);

          const activeMeta = (window.__tsbChannelsMeta && window.__tsbChannelsMeta[String(it.chat_id)]) || {};
          if (it.can_comment || (it.reply_count && it.reply_count > 0) || activeMeta.broadcast) {
            const cBar = document.createElement('button');
            cBar.type = 'button';
            cBar.className = 'tg-comment-strip';
            cBar.setAttribute('data-act', 'comment');
            const cLabel = (it.reply_count && it.reply_count > 0)
              ? `${it.reply_count} comment${it.reply_count === 1 ? '' : 's'}`
              : 'Leave a comment';
            cBar.innerHTML = `<span class="tg-cs-left"><span class="tg-cs-ico">💬</span><span>${escHtml(cLabel)}</span></span><span class="tg-cs-chev">›</span>`;
            row.appendChild(cBar);
          }

          const fwdBtn = document.createElement('button');
          fwdBtn.type = 'button';
          fwdBtn.className = 'tg-float-fwd';
          fwdBtn.setAttribute('data-act', 'forward');
          fwdBtn.title = 'Forward message';
          fwdBtn.innerHTML = '↪';
          row.appendChild(fwdBtn);
        }
        const chkEl = document.createElement('span');
        chkEl.className = 'tg-sel-check';
        chkEl.textContent = '✓';
        row.appendChild(chkEl);

        // Wire clickable #hashtags -> commits tag pill & triggers real TDLib + live search!
        row.querySelectorAll('.tg-hashtag').forEach(el => {
          el.addEventListener('click', (ev) => {
            ev.stopPropagation();
            const tag = (el.getAttribute('data-tag') || '').trim();
            if (tag) executeCommittedSearch(tag);
          });
        });

        // Wire thumbnail Play button AND all 6 right-aligned card action buttons
        row.querySelectorAll('[data-act]').forEach(btn => {
          btn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            handleCardAction(btn.getAttribute('data-act'), it);
          });
        });

        row.addEventListener('click', (ev) => {
          if (feed.dataset.tsbSuppressClick) return;
          applyExplorerClick(it.message_id, {
            shiftKey: ev.shiftKey,
            ctrlKey: ev.ctrlKey || ev.metaKey
          });
        });

        // v4.47.0 Issue 1 Fix: Render every message bubble uniformly without spawning an inconsistent
        // full-width .tg-album-group box on cache-miss re-renders (e.g. after reply-quote jump + send).
        frag.appendChild(row);
      }

      // Preserve optimistic upload rows while patching feed incrementally
      const optRows = Array.from(feed.querySelectorAll('.tg-msg-row.tsb-optimistic'));
      while (feed.firstChild) feed.removeChild(feed.firstChild);
      feed.appendChild(frag);
      optRows.forEach(r => feed.appendChild(r));
      __tsbRenderedChatId = curChatIdStr;
      __tsbRenderedMode = viewPrefs.mode;
      syncSelectionUI();
      if (opts && opts.preserveScrollAnchor) {
        const delta = feed.scrollHeight - prevScrollHeight;
        feed.scrollTop = Math.max(0, prevScrollTop + delta);
      } else if (opts && opts.skipAutoScroll) {
        // Explicit jump handler controls exact scrollTop directly
      } else if (!sameChat) {
        const mem = __tsbChatScrollMem[curChatIdStr];
        if (mem && mem.atBottom === false && mem.anchorMsgId > 0) {
          // Mechanism B: Restore exact last-scrolled message for THIS specific chat!
          __tsbAtBottomPinned = false;
          __tsbJumpLockUntil = Date.now() + 1200;
          feed.dataset.tsbUserScrolledUp = '1';
          const targetRow = feed.querySelector(`.tg-msg-row[data-message-id="${mem.anchorMsgId}"]`);
          if (targetRow) {
            const pos = Math.max(0, targetRow.offsetTop + Number(mem.anchorOffsetPx || 0));
            feed.scrollTop = pos;
            requestAnimationFrame(() => {
              const r2 = feed.querySelector(`.tg-msg-row[data-message-id="${mem.anchorMsgId}"]`);
              if (r2) feed.scrollTop = Math.max(0, r2.offsetTop + Number(mem.anchorOffsetPx || 0));
            });
          } else if (mem.inHistoryWindow && typeof window.__tsbJumpToMessageInstant === 'function') {
            window.__tsbJumpToMessageInstant(curChatIdStr, mem.anchorMsgId, { silentFlash: true, offsetPx: mem.anchorOffsetPx });
          } else {
            // Fallback to Mechanism A if saved message is unavailable
            __tsbAtBottomPinned = true;
            __tsbChatOpenUntil = Date.now() + 1000;
            feed.dataset.tsbUserScrolledUp = '';
            feed.scrollTop = feed.scrollHeight;
          }
        } else {
          // Mechanism A: Absolutely stay at the latest message until explicit older retrieval!
          __tsbAtBottomPinned = true;
          __tsbInHistoryWindow = false;
          __tsbChatOpenUntil = Date.now() + 1000;
          feed.dataset.tsbUserScrolledUp = '';
          if (viewPrefs.sortBy === 'date-asc') {
            feed.scrollTop = feed.scrollHeight;
            requestAnimationFrame(() => {
              if (feed && __tsbAtBottomPinned && Date.now() > __tsbJumpLockUntil) feed.scrollTop = feed.scrollHeight;
            });
            setTimeout(() => {
              if (feed && __tsbAtBottomPinned && Date.now() > __tsbJumpLockUntil) feed.scrollTop = feed.scrollHeight;
            }, 180);
          }
        }
      } else if (__tsbAtBottomPinned && Date.now() > __tsbJumpLockUntil && viewPrefs.sortBy === 'date-asc') {
        feed.scrollTop = feed.scrollHeight;
      } else {
        feed.scrollTop = prevScrollTop;
      }
    } finally {
      rendering = false;
    }
  }

  // =========================================================================
  // 5. Hot-Reload Search Input, Tag Pill X Buttons & Filter Checkboxes
  // =========================================================================
  function bindHotReloadSearchAndFilters() {
    const qInput = document.getElementById('channel-search');
    if (qInput && !qInput.dataset.tsbHotBound) {
      qInput.dataset.tsbHotBound = '1';
      qInput.addEventListener('input', () => applyLiveFilterSortAndRender(true));
      qInput.addEventListener('keyup', () => applyLiveFilterSortAndRender(true));
    }
    // Live-bind Media / Text-only / Other checkboxes & A/a button
    document.querySelectorAll('input[type="checkbox"]').forEach(cb => {
      if (!cb.dataset.tsbFilterBound) {
        cb.dataset.tsbFilterBound = '1';
        cb.addEventListener('change', () => applyLiveFilterSortAndRender(true));
      }
    });
    const aaBtn = Array.from(document.querySelectorAll('button')).find(b => b.textContent.trim() === 'A/a');
    if (aaBtn && !aaBtn.dataset.tsbAaBound) {
      aaBtn.dataset.tsbAaBound = '1';
      aaBtn.addEventListener('click', () => setTimeout(() => applyLiveFilterSortAndRender(true), 20));
    }
    // Replace any crude text '×' inside search tag remove buttons with crisp SVG_X & hot-reload on click!
    document.querySelectorAll('.channel-search-tag button, .search-tag button, .query-tag button').forEach(btn => {
      if (!btn.dataset.tsbPolished) {
        btn.dataset.tsbPolished = '1';
        btn.innerHTML = SVG_X;
        btn.addEventListener('click', () => setTimeout(() => applyLiveFilterSortAndRender(true), 30));
      }
    });
  }

  // =========================================================================
  // 6. Item View ▾ Switcher Menu (Exact Image 5: 7 Views + Sort By + Group By)
  // =========================================================================
  const VIEW_OPTIONS = [
    { id: 'large-icons',    label: 'Large Icons',          icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="1.5" width="5.5" height="5.5" rx="1"/><rect x="9" y="1.5" width="5.5" height="5.5" rx="1"/><rect x="1.5" y="9" width="5.5" height="5.5" rx="1"/><rect x="9" y="9" width="5.5" height="5.5" rx="1"/></svg>' },
    { id: 'small-icons',    label: 'Small Icons',          icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="1.5" width="3.5" height="3.5" rx=".7"/><rect x="6.2" y="1.5" width="3.5" height="3.5" rx=".7"/><rect x="11" y="1.5" width="3.5" height="3.5" rx=".7"/><rect x="1.5" y="6.2" width="3.5" height="3.5" rx=".7"/><rect x="6.2" y="6.2" width="3.5" height="3.5" rx=".7"/><rect x="11" y="6.2" width="3.5" height="3.5" rx=".7"/><rect x="1.5" y="11" width="3.5" height="3.5" rx=".7"/><rect x="6.2" y="11" width="3.5" height="3.5" rx=".7"/><rect x="11" y="11" width="3.5" height="3.5" rx=".7"/></svg>' },
    { id: 'list',           label: 'List',                 icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="2.5" width="13" height="2.2" rx="1"/><rect x="1.5" y="6.9" width="13" height="2.2" rx="1"/><rect x="1.5" y="11.3" width="13" height="2.2" rx="1"/></svg>' },
    { id: 'details',        label: 'Details',              icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="2" width="5" height="2.4" rx=".8"/><rect x="8" y="2" width="6.5" height="2.4" rx=".8"/><rect x="1.5" y="6.8" width="5" height="2.4" rx=".8"/><rect x="8" y="6.8" width="6.5" height="2.4" rx=".8"/><rect x="1.5" y="11.6" width="5" height="2.4" rx=".8"/><rect x="8" y="11.6" width="6.5" height="2.4" rx=".8"/></svg>' },
    { id: 'details-thumbs', label: 'Details + Thumbnails', icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="2" width="5.5" height="4.8" rx="1"/><rect x="8.5" y="2.5" width="6" height="1.6" rx=".7"/><rect x="8.5" y="5" width="4.5" height="1.5" rx=".7"/><rect x="1.5" y="9" width="5.5" height="4.8" rx="1"/><rect x="8.5" y="9.5" width="6" height="1.6" rx=".7"/><rect x="8.5" y="12" width="4.5" height="1.5" rx=".7"/></svg>' },
    { id: 'thumbnails',     label: 'Thumbnails',           icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="none" stroke="currentColor" stroke-width="1.5"><rect x="1.8" y="2.5" width="12.4" height="11" rx="1.5"/><path d="M2 11l3.5-3.5L8.5 10.5l2.5-2.5L14 11"/></svg>' },
    { id: 'tiles',          label: 'Tiles',                icon: '<svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="2" width="5" height="5" rx="1"/><rect x="8" y="2.5" width="6.5" height="1.6" rx=".7"/><rect x="8" y="5" width="5" height="1.5" rx=".7"/><rect x="1.5" y="9" width="5" height="5" rx="1"/><rect x="8" y="9.5" width="6.5" height="1.6" rx=".7"/><rect x="8" y="12" width="5" height="1.5" rx=".7"/></svg>' }
  ];
  const SORT_OPTIONS = [
    { id: 'date-desc', label: 'Date (Newest First)' },
    { id: 'date-asc',  label: 'Date (Oldest First)' },
    { id: 'name-asc',  label: 'Name (A–Z)' },
    { id: 'name-desc', label: 'Name (Z–A)' },
    { id: 'size-desc', label: 'Size (Largest First)' },
    { id: 'size-asc',  label: 'Size (Smallest First)' },
    { id: 'id-desc',   label: 'Message ID' }
  ];
  const GROUP_OPTIONS = [
    { id: 'date', label: 'Date' },
    { id: 'type', label: 'File Type' },
    { id: 'none', label: 'None' }
  ];

  function renderViewMenuHtml() {
    return `
      ${VIEW_OPTIONS.map(v => `
        <div class="tsb-vm-item ${viewPrefs.mode === v.id ? 'active' : ''}" data-view-mode="${v.id}">
          <span class="tsb-vm-icon">${v.icon}<span class="tsb-vm-chk">${SVG_CHECK}</span></span>
          <span>${v.label}</span>
        </div>
      `).join('')}
      <div class="tsb-vm-sep"></div>
      <div class="tsb-vm-item" data-sub="sort">
        <span class="tsb-vm-icon"><svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><path d="M3 3h10v2H3V3zm0 4h7v2H3V7zm0 4h4v2H3v-2z"/></svg></span>
        <span>Sort By</span><span class="tsb-vm-arrow">▸</span>
        <div class="tsb-vm-sub">
          ${SORT_OPTIONS.map(s => `
            <div class="tsb-vm-item ${viewPrefs.sortBy === s.id ? 'active' : ''}" data-sort-by="${s.id}">
              <span>${s.label}</span>
              ${viewPrefs.sortBy === s.id ? `<span style="margin-left:auto;color:#10b981;">${SVG_CHECK}</span>` : ''}
            </div>
          `).join('')}
        </div>
      </div>
      <div class="tsb-vm-item" data-sub="group">
        <span class="tsb-vm-icon"><svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><rect x="1.5" y="2" width="13" height="2" rx=".8"/><rect x="1.5" y="6" width="5.5" height="3.2" rx=".8"/><rect x="9" y="6" width="5.5" height="3.2" rx=".8"/><rect x="1.5" y="11" width="5.5" height="3.2" rx=".8"/></svg></span>
        <span>Group By</span><span class="tsb-vm-arrow">▸</span>
        <div class="tsb-vm-sub">
          ${GROUP_OPTIONS.map(g => `
            <div class="tsb-vm-item ${viewPrefs.groupBy === g.id ? 'active' : ''}" data-group-by="${g.id}">
              <span>${g.label}</span>
              ${viewPrefs.groupBy === g.id ? `<span style="margin-left:auto;color:#10b981;">${SVG_CHECK}</span>` : ''}
            </div>
          `).join('')}
        </div>
      </div>
    `;
  }

  function ensureViewSwitcher(toolbarRow) {
    if (document.getElementById('tsb-view-wrap')) return;
    const wrap = document.createElement('div');
    wrap.id = 'tsb-view-wrap';
    wrap.className = 'tsb-view-wrap';
    wrap.innerHTML = `
      <button type="button" id="tsb-view-btn" title="Change Item View, Sort By, Group By">View ▾</button>
      <div id="tsb-view-menu">${renderViewMenuHtml()}</div>
    `;
    const mediaBtn = Array.from(toolbarRow.children).find(el => el.textContent && el.textContent.includes('Media Only'));
    if (mediaBtn && mediaBtn.nextSibling) toolbarRow.insertBefore(wrap, mediaBtn.nextSibling);
    else toolbarRow.appendChild(wrap);

    const btn = wrap.querySelector('#tsb-view-btn');
    const menu = wrap.querySelector('#tsb-view-menu');
    btn.addEventListener('click', (e) => {
      e.stopPropagation();
      menu.innerHTML = renderViewMenuHtml();
      bindMenuClicks(menu);
      menu.classList.toggle('open');
    });
    document.addEventListener('click', (e) => {
      if (!wrap.contains(e.target)) menu.classList.remove('open');
    });
  }

  function bindMenuClicks(menu) {
    menu.querySelectorAll('[data-view-mode]').forEach(el => {
      el.addEventListener('click', (e) => {
        e.stopPropagation();
        viewPrefs.mode = el.getAttribute('data-view-mode');
        saveViewPrefs();
        menu.classList.remove('open');
        applyLiveFilterSortAndRender(true);
      });
    });
    menu.querySelectorAll('[data-sort-by]').forEach(el => {
      el.addEventListener('click', (e) => {
        e.stopPropagation();
        viewPrefs.sortBy = el.getAttribute('data-sort-by');
        saveViewPrefs();
        menu.classList.remove('open');
        applyLiveFilterSortAndRender(true);
      });
    });
    menu.querySelectorAll('[data-group-by]').forEach(el => {
      el.addEventListener('click', (e) => {
        e.stopPropagation();
        viewPrefs.groupBy = el.getAttribute('data-group-by');
        saveViewPrefs();
        menu.classList.remove('open');
        applyLiveFilterSortAndRender(true);
      });
    });
  }

  // =========================================================================
  // 7. Upload Queue HUD + Popup (Tick / Cross Thumbnail Overlays + Totals)
  // =========================================================================
  let lastQueueSnap = {
    active_count: 0, queued_count: 0, completed_count: 0, failed_count: 0,
    remaining_count: 0, current: null, jobs: []
  };

  const popupBg = document.createElement('div');
  popupBg.id = 'tsb-upload-popup-bg';
  popupBg.innerHTML = `
    <div id="tsb-upload-popup" role="dialog" aria-modal="true" aria-label="Upload Queue">
      <div class="tsb-uq-hdr">
        <h3>
          📤 Upload Queue
          <span class="tsb-up-count idle" id="tsb-uq-hdr-badge">0 left</span>
          <span class="tsb-up-stat-ok" id="tsb-uq-hdr-ok">✓ 0 done</span>
          <span class="tsb-up-stat-fail" id="tsb-uq-hdr-fail">✕ 0 failed</span>
        </h3>
        <div class="tsb-uq-hdr-actions">
          <button type="button" class="tsb-uq-clear" id="tsb-uq-clear" title="Remove completed/cancelled items">Clear Done</button>
          <button type="button" class="tsb-uq-clear-all" id="tsb-uq-clear-all" title="Force-cancel all uploads right away and clear entire queue">Clear Queue</button>
          <button type="button" class="tsb-uq-close" id="tsb-uq-close" title="Close (Esc)">${SVG_X}</button>
        </div>
      </div>
      <div class="tsb-uq-speed-bar" id="tsb-uq-speed-bar">
        <span class="tsb-uq-group-speed" id="tsb-uq-hdr-speed" style="display:none;font-variant-numeric:tabular-nums;"></span>
      </div>
      <div class="tsb-uq-list" id="tsb-uq-list">
        <div class="tsb-uq-empty">No uploads in queue. Drag &amp; drop files into the Items List to start uploading.</div>
      </div>
    </div>
  `;
  document.body.appendChild(popupBg);

  document.getElementById('tsb-uq-close').addEventListener('click', () => popupBg.classList.remove('open'));
  popupBg.addEventListener('click', (e) => { if (e.target === popupBg) popupBg.classList.remove('open'); });
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && popupBg.classList.contains('open')) popupBg.classList.remove('open');
  });
  document.getElementById('tsb-uq-clear').addEventListener('click', async () => {
    try {
      // Group-aware local queue clean (Point 2): keep completed items of active groups
      const q = window.__tsbLocalUploadQueue || [];
      const activeGids = new Set(q.filter(x => x.groupId && (x.status === 'queued' || x.status === 'staging' || x.status === 'uploading' || x.status === 'retrying' || x.status === 'failed')).map(x => x.groupId));
      window.__tsbLocalUploadQueue = q.filter(x => {
        if (x.status === 'cancelled') return false;
        if (x.status === 'completed') {
          if (!x.groupId) return false;
          return activeGids.has(x.groupId);
        }
        return true;
      });
      await fetch('/api/channel-browser/uploads/clear', { method: 'POST' });
      const _listEl = document.getElementById('tsb-uq-list');
      if (_listEl) _listEl.innerHTML = '';
      await pollUploadQueue();
    } catch (_) {}
  });
  document.getElementById('tsb-uq-clear-all').addEventListener('click', async () => {
    window.__tsbClearInFlight = true;
    try {
      if (typeof __tsbActiveXhr !== 'undefined' && __tsbActiveXhr) {
        try { __tsbActiveXhr.abort(); } catch (_) {}
      }
      window.__tsbLocalUploadQueue = [];
      const emptySnap = { active_count: 0, queued_count: 0, completed_count: 0, failed_count: 0, remaining_count: 0, current: null, jobs: [] };
      if (typeof __tsbLastBackendSnap !== 'undefined') __tsbLastBackendSnap = emptySnap;
      lastQueueSnap = emptySnap;
      if (typeof refreshUnifiedUploadUI === 'function') refreshUnifiedUploadUI();
      else renderUploadQueue(emptySnap);
      const fetchFn = (typeof _origFetch === 'function') ? _origFetch : fetch;
      const r = await fetchFn('/api/channel-browser/uploads/clear-all', { method: 'POST' });
      if (r.ok) {
        const d = await r.json();
        if (d && d.queue) {
          window.__tsbMinQueueRev = Math.max(window.__tsbMinQueueRev || 0, Number(d.queue.queue_rev || 0));
          window.__tsbMinCancelGen = Math.max(window.__tsbMinCancelGen || 0, Number(d.queue.cancel_gen || 0));
          window.__tsbClearInFlight = false;
          if (typeof handleBackendUploadSync === 'function') handleBackendUploadSync(d.queue);
          else renderUploadQueue(d.queue);
        } else {
          window.__tsbClearInFlight = false;
          await pollUploadQueue();
        }
      } else {
        window.__tsbClearInFlight = false;
        await pollUploadQueue();
      }
    } catch (_) {
      window.__tsbClearInFlight = false;
    }
  });
  document.addEventListener('click', async (e) => {
    const rbtn = e.target && e.target.closest ? e.target.closest('.tsb-uq-retry-btn[data-retry-id]') : null;
    if (rbtn) {
      e.preventDefault(); e.stopPropagation();
      const jid = rbtn.getAttribute('data-retry-id');
      rbtn.disabled = true;
      const loc = (window.__tsbLocalUploadQueue || []).find(x => x.clientId === jid);
      if (loc && !loc.serverJobId) {
        loc.status = 'queued'; loc.error = '';
        if (typeof pumpLocalUploadQueue === 'function') pumpLocalUploadQueue();
        if (typeof refreshUnifiedUploadUI === 'function') refreshUnifiedUploadUI();
      } else {
        try {
          const r = await _origFetch('/api/channel-browser/uploads/retry', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ id: jid })
          });
          const d = await r.json().catch(() => ({}));
          if (!r.ok || d.ok === false) {
            rbtn.disabled = false;
            const errMsg = d.error || 'Retry failed (check Telegram limits or server warning)';
            if (typeof showTgToast === 'function') showTgToast('⚠ ' + errMsg, 7000);
          }
          if (d.queue && typeof handleBackendUploadSync === 'function') handleBackendUploadSync(d.queue);
          else await pollUploadQueue();
        } catch (err) {
          rbtn.disabled = false;
          if (typeof showTgToast === 'function') showTgToast('⚠ Retry error: ' + String(err), 6000);
        }
      }
      return;
    }
    const dbtn = e.target && e.target.closest ? e.target.closest('.tsb-uq-dismiss[data-dismiss-id]') : null;
    if (dbtn) {
      e.preventDefault(); e.stopPropagation();
      const jid = dbtn.getAttribute('data-dismiss-id');
      dbtn.disabled = true;
      window.__tsbLocalUploadQueue = (window.__tsbLocalUploadQueue || []).filter(x => x.clientId !== jid && String(x.serverJobId || '') !== jid);
      try {
        const r = await _origFetch('/api/channel-browser/uploads/remove', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ id: jid })
        });
        if (r.ok) { const d = await r.json(); if (d.queue && typeof handleBackendUploadSync === 'function') handleBackendUploadSync(d.queue); else await pollUploadQueue(); }
      } catch (_) {}
    }
  }, true);

  function ensureToolbarWidgets() {
    const refreshBtn = document.getElementById('channel-refresh-btn') ||
      Array.from(document.querySelectorAll('button')).find(b => b.textContent.trim() === 'Refresh');
    if (!refreshBtn || !refreshBtn.parentElement) return;
    const row = refreshBtn.parentElement;
    row.classList.add('tsb-toolbar-inline');
    ensureViewSwitcher(row);

    if (!document.getElementById('tsb-upload-hud')) {
      const hud = document.createElement('div');
      hud.id = 'tsb-upload-hud';
      hud.title = 'Click to open detailed Upload Queue';
      hud.innerHTML = `
        <div class="tsb-up-top">
          <span class="tsb-up-title" id="tsb-up-hud-title">Uploads: Idle</span>
          <span class="tsb-up-stats">
            <span class="tsb-up-stat-ok" id="tsb-up-hud-ok">✓ 0</span>
            <span class="tsb-up-stat-fail" id="tsb-up-hud-fail">✕ 0</span>
            <span class="tsb-up-count idle" id="tsb-up-hud-count">0 left</span>
          </span>
        </div>
        <div class="tsb-up-cap" id="tsb-up-hud-cap">Click to view upload queue</div>
        <div class="tsb-up-bar-wrap"><div class="tsb-up-bar-fill" id="tsb-up-hud-bar"></div></div>
      `;
      hud.addEventListener('click', () => {
        popupBg.classList.add('open');
        renderUploadQueue(lastQueueSnap);
        pollUploadQueue();
      });
      row.appendChild(hud);
    }
  }

  function renderUploadQueue(snap) {
    lastQueueSnap = snap || lastQueueSnap;
    ensureToolbarWidgets();

    const rem  = Number(lastQueueSnap.remaining_count || 0);
    const done = Number(lastQueueSnap.completed_count || 0);
    const fail = Number(lastQueueSnap.failed_count || 0);
    const cur  = lastQueueSnap.current;

    const titleEl = document.getElementById('tsb-up-hud-title');
    const countEl = document.getElementById('tsb-up-hud-count');
    const okEl    = document.getElementById('tsb-up-hud-ok');
    const failEl  = document.getElementById('tsb-up-hud-fail');
    const capEl   = document.getElementById('tsb-up-hud-cap');
    const barEl   = document.getElementById('tsb-up-hud-bar');

    if (okEl) okEl.textContent = `✓ ${done}`;
    if (failEl) failEl.textContent = `✕ ${fail}`;

    if (titleEl && countEl && capEl && barEl) {
      if (cur && rem > 0) {
        const pct = Math.round(Number(cur.progress_pct || 0));
        titleEl.textContent = `⬆ ${cur.file_name} (${pct}%)`;
        countEl.textContent = `${rem} left`;
        countEl.className = 'tsb-up-count';
        capEl.textContent = cur.caption ? cur.caption : '(No caption)';
        barEl.style.width = `${Math.max(2, Math.min(100, pct))}%`;
      } else {
        titleEl.textContent = 'Uploads: Idle';
        countEl.textContent = '0 left';
        countEl.className = 'tsb-up-count idle';
        capEl.textContent = done > 0 || fail > 0 ? `${done} succeeded • ${fail} failed` : 'Click to view upload queue';
        barEl.style.width = '0%';
      }
    }

    const hdrBadge = document.getElementById('tsb-uq-hdr-badge');
    if (hdrBadge) { hdrBadge.textContent = `${rem} left`; hdrBadge.className = rem > 0 ? 'tsb-up-count' : 'tsb-up-count idle'; }
    const hdrOk = document.getElementById('tsb-uq-hdr-ok');
    if (hdrOk) hdrOk.textContent = `✓ ${done} done`;
    const hdrFail = document.getElementById('tsb-uq-hdr-fail');
    if (hdrFail) hdrFail.textContent = `✕ ${fail} failed`;

    const hdrSpeed = document.getElementById('tsb-uq-hdr-speed');
    const hdrSpeedBar = document.getElementById('tsb-uq-speed-bar');
    if (hdrSpeed) {
      const allJobs = Array.isArray(lastQueueSnap.jobs) ? lastQueueSnap.jobs : [];
      const activeJobs = allJobs.filter(j => j.status === 'uploading' || j.status === 'staging' || j.status === 'queued' || j.status === 'retrying');
      if (activeJobs.length > 0) {
        const speedSum = activeJobs.reduce((acc, j) => acc + Math.max(0, Number(j.speed_bps || 0)), 0);
        const wireBps = Math.max(0, Number(lastQueueSnap.wire_tx_bps || 0));
        const curBps = speedSum > 0 ? speedSum : wireBps;
        const remBytes = activeJobs.reduce((acc, j) => acc + Math.max(0, Number(j.total_bytes || 0) - Number(j.uploaded_bytes || 0)), 0);
        const fmtSp = (b) => b >= 1048576 ? (b / 1048576).toFixed(2) + ' MB/s' : (b >= 1024 ? (b / 1024).toFixed(1) + ' KB/s' : Math.round(b) + ' B/s');
        const fmtE = (s) => {
          if (!isFinite(s) || s <= 0) return '';
          const sec = Math.ceil(s);
          if (sec < 60) return `${sec}s`;
          const m = Math.floor(sec / 60), r = sec % 60;
          return m < 60 ? `${m}m ${r}s` : `${Math.floor(m / 60)}h ${m % 60}m`;
        };
        if (curBps > 0) {
          const etaTxt = remBytes > 0 ? fmtE(remBytes / curBps) : '';
          hdrSpeed.textContent = etaTxt ? `Total Network Speed: ${fmtSp(curBps)} • ETA ${etaTxt}` : `Total Network Speed: ${fmtSp(curBps)}`;
        } else {
          hdrSpeed.textContent = 'Total Network Speed: starting…';
        }
        hdrSpeed.style.display = 'inline-block';
        if (hdrSpeedBar) hdrSpeedBar.classList.add('active');
      } else {
        hdrSpeed.textContent = '';
        hdrSpeed.style.display = 'none';
        if (hdrSpeedBar) hdrSpeedBar.classList.remove('active');
      }
    }

    const listEl = document.getElementById('tsb-uq-list');
    if (!listEl) return;
    const jobs = Array.isArray(lastQueueSnap.jobs) ? lastQueueSnap.jobs : [];
    if (!jobs.length) {
      listEl.innerHTML = '<div class="tsb-uq-empty">No uploads in queue. Drag &amp; drop files into the Items List to start uploading.</div>';
      const wb = document.getElementById('tsb-uq-warn-banner');
      if (wb) wb.remove();
      return;
    }
    const failedJobs = jobs.filter(j => j.status === 'failed' && j.error);
    let warnBanner = document.getElementById('tsb-uq-warn-banner');
    if (failedJobs.length) {
      if (!warnBanner) {
        warnBanner = document.createElement('div');
        warnBanner.id = 'tsb-uq-warn-banner';
        warnBanner.style.cssText = 'margin:0 0 10px 0;padding:10px 12px;border-radius:10px;background:rgba(220,38,38,0.16);border:1px solid rgba(248,113,113,0.45);color:#fecaca;font-size:12.5px;line-height:1.45;';
        listEl.parentElement && listEl.parentElement.insertBefore(warnBanner, listEl);
      }
      const firstErr = failedJobs[0];
      warnBanner.innerHTML = `<strong style="color:#fca5a5;">⚠ Telegram Upload Warning (${failedJobs.length} failed):</strong> ${escHtml(firstErr.file_name || 'File')} — ${escHtml(firstErr.error)}`;
    } else if (warnBanner) {
      warnBanner.remove();
    }
    const buildActionsHtml = (j) => {
      const st = String(j.status || '');
      const canCancel = (st === 'queued' || st === 'uploading' || st === 'staging' || st === 'retrying');
      const canRetry = (st === 'failed' || st === 'retrying');
      const canDismiss = (st === 'completed' || st === 'failed' || st === 'cancelled');
      const parts = [];
      if (canRetry) {
        if (j.permanent_fail) {
          parts.push(`<span class="tsb-uq-badge failed" style="font-size:10px;padding:2px 6px;" title="${escHtml(j.error || 'Permanent Telegram restriction')}">⚠ Unretriable</span>`);
        } else {
          parts.push(`<button type="button" class="tsb-uq-retry-btn" data-retry-id="${escHtml(j.id)}" title="Retry upload now (preserves group order)">↻ Retry</button>`);
        }
      }
      if (canCancel) {
        parts.push(`<button type="button" class="tsb-uq-cancel" data-cancel-id="${escHtml(j.id)}" title="Cancel upload">${SVG_X}</button>`);
      }
      if (canDismiss) {
        parts.push(`<button type="button" class="tsb-uq-dismiss" data-dismiss-id="${escHtml(j.id)}" title="Remove from queue">${SVG_X}</button>`);
      }
      return `<div class="tsb-uq-actions">${parts.join('')}</div>`;
    };

    const fmtSpeed = (bps) => {
      const v = Number(bps || 0);
      if (v <= 0) return '';
      if (v >= 1048576) return `${(v / 1048576).toFixed(2)} MB/s`;
      if (v >= 1024) return `${(v / 1024).toFixed(1)} KB/s`;
      return `${Math.round(v)} B/s`;
    };
    const fmtEta = (sec) => {
      const s = Math.round(Number(sec));
      if (!Number.isFinite(s) || s < 0) return '';
      if (s === 0) return 'ETA <1s';
      const h = Math.floor(s / 3600);
      const m = Math.floor((s % 3600) / 60);
      const r = s % 60;
      if (h > 0) return `ETA ${h}h ${m}m ${r}s`;
      if (m > 0) return `ETA ${m}m ${r}s`;
      return `ETA ${r}s`;
    };
    const wireBps = Math.max(0, Number((lastQueueSnap && lastQueueSnap.wire_tx_bps) || 0));
    const wireSent = Math.max(0, Number((lastQueueSnap && lastQueueSnap.wire_batch_tx_bytes) || 0));
    if (!window.__tsbCollapsedUploadGroups) window.__tsbCollapsedUploadGroups = new Set();
    const getDisplayState = (j) => {
      const tot = Math.max(0, Number(j.total_bytes || 0));
      const up = Math.max(0, Number(j.uploaded_bytes || 0));
      const rawPct = Math.round(Number(j.progress_pct || 0));
      if (j.status === 'completed') return { cls: 'completed', label: 'DONE', pct: 100 };
      if (j.status === 'uploading') {
        if (tot > 0 && up >= tot) {
          return { cls: 'uploaded', label: 'UPLOADED', pct: 100 };
        }
        const fid = Number(j.td_file_id || 0);
        const sp = Number(j.speed_bps || 0);
        if (up === 0 && fid === 0 && sp <= 0) {
          return { cls: 'queued', label: 'QUEUED', pct: 0 };
        }
        return { cls: 'uploading', label: 'UPLOADING', pct: Math.min(99, rawPct) };
      }
      if (j.status === 'queued') return { cls: 'queued', label: 'QUEUED', pct: 0 };
      return { cls: String(j.status || 'queued'), label: String(j.status || 'queued').toUpperCase(), pct: rawPct };
    };
    const buildMetaText = (j) => {
      const tot = Math.max(0, Number(j.total_bytes || 0));
      const up = Math.max(0, Number(j.uploaded_bytes || 0));
      const ds = getDisplayState(j);
      const parts = [`${ds.pct}%`, `${fmtBytes(up)} / ${fmtBytes(tot)}`];
      if (ds.cls === 'completed') {
        parts.push('Sent to Telegram');
      } else if (ds.cls === 'uploaded') {
        parts.push('Uploaded — waiting for album');
      } else if (ds.cls === 'queued') {
        parts.push('Queued for upload…');
      } else if (ds.cls === 'uploading') {
        const sp = fmtSpeed(j.speed_bps);
        if (sp) {
          parts.push(`Current Speed: ${sp}`);
          const eta = fmtEta(j.eta_sec);
          if (eta) parts.push(eta);
        } else {
          parts.push('Uploading…');
        }
      } else if (j.status === 'retrying' && j.retry_count) {
        parts.push(`Retry #${j.retry_count}`);
      }
      if (j.error) parts.push(j.error);
      return parts.join(' • ');
    };

    // Group jobs chronologically by batch_id (single user batch stays ONE group even if >10 files!)
    const groups = [];
    const groupMap = new Map();
    jobs.forEach((j, idx) => {
      const bKey = (j.batch_id && String(j.batch_id).trim()) ? String(j.batch_id)
                 : ((j.group_id && String(j.group_id).trim()) ? String(j.group_id) : ('single_' + String(j.id || idx)));
      if (!groupMap.has(bKey)) {
        const grp = { key: bKey, replyToId: Number(j.reply_to_message_id || 0), replyCaption: String(j.reply_to_caption || '').trim(), items: [] };
        groupMap.set(bKey, grp);
        groups.push(grp);
      }
      const grp = groupMap.get(bKey);
      if (!grp.replyCaption && j.reply_to_caption) grp.replyCaption = String(j.reply_to_caption).trim();
      if (!grp.replyToId && j.reply_to_message_id) grp.replyToId = Number(j.reply_to_message_id);
      grp.items.push(j);
    });

    if (!window.__tsbGroupSpeedEma) window.__tsbGroupSpeedEma = Object.create(null);
    const calcGroupSummary = (items, grpKey) => {
      let done = 0, failed = 0, uploadedWaiting = 0, activeSpeedSum = 0, remainingBytes = 0, totalGroupBytes = 0, activeCount = 0;
      items.forEach(x => {
        if (x.status === 'completed') { done++; return; }
        if (x.status === 'failed') { failed++; return; }
        if (x.status === 'cancelled') return;
        const tot = Math.max(0, Number(x.total_bytes || 0));
        const up = Math.max(0, Number(x.uploaded_bytes || 0));
        totalGroupBytes += tot;
        remainingBytes += Math.max(0, tot - up);
        if (x.status === 'uploading') {
          if (tot > 0 && up >= tot) {
            uploadedWaiting++;
          } else {
            activeCount++;
            const sp = Number(x.speed_bps || 0);
            if (sp > 0) activeSpeedSum += sp;
          }
        }
      });
      let metricsText = '';
      const nowMs = Date.now();
      const emaKey = grpKey || '_default';
      if (activeCount > 0) {
        if (activeSpeedSum > 0) {
          metricsText = (remainingBytes > 0)
            ? `Current Speed: ${fmtSpeed(activeSpeedSum)} • ${fmtEta(remainingBytes / activeSpeedSum)}`
            : `Current Speed: ${fmtSpeed(activeSpeedSum)} • Finalizing…`;
        } else if (wireBps > 4096) {
          if (wireSent > 0 && totalGroupBytes > wireSent) {
            metricsText = `Current Speed: ${fmtSpeed(wireBps)} • ${fmtBytes(wireSent)} / ${fmtBytes(totalGroupBytes)} • ${fmtEta((totalGroupBytes - wireSent) / wireBps)}`;
          } else if (wireSent > 0) {
            metricsText = `Current Speed: ${fmtSpeed(wireBps)} • ${fmtBytes(wireSent)} sent`;
          } else {
            metricsText = `Current Speed: ${fmtSpeed(wireBps)}`;
          }
        } else if (remainingBytes === 0) {
          metricsText = wireSent > 0
            ? `Finalizing on Telegram… (${fmtBytes(wireSent)} sent)`
            : 'Finalizing on Telegram…';
        } else {
          metricsText = 'Current Speed: starting…';
        }
      }
      let statText = (uploadedWaiting > 0)
        ? (done > 0 ? `${done}/${items.length} done • ${uploadedWaiting} uploaded` : `${uploadedWaiting}/${items.length} uploaded`)
        : `${done}/${items.length} done`;
      if (failed > 0) statText += ` • ${failed} failed`;
      return { done, failed, uploadedWaiting, total: items.length, metricsText, statText };
    };

    const existingGroupEls = Array.from(listEl.querySelectorAll('.tsb-uq-group'));
    const existingGroupKeys = existingGroupEls.map(el => el.getAttribute('data-group-key') || '').join('|');
    const nextGroupKeys = groups.map(g => String(g.key)).join('|');
    const hasEmptyGroup = existingGroupEls.some(el => el.querySelectorAll('.tsb-uq-item').length === 0);
    if (window.__tsbGroupSpeedEma) {
      const activeKeySet = new Set(groups.map(g => String(g.key)));
      Object.keys(window.__tsbGroupSpeedEma).forEach(k => { if (!activeKeySet.has(k)) delete window.__tsbGroupSpeedEma[k]; });
    }
    const existingIds = Array.from(listEl.querySelectorAll('.tsb-uq-item')).map(el => el.getAttribute('data-job-id')).join('|');
    const nextIds = jobs.map(j => String(j.id)).join('|');
    if (existingIds === nextIds && existingGroupKeys === nextGroupKeys && !hasEmptyGroup && nextIds.length > 0 && existingGroupEls.length === groups.length) {
      // In-place update preserves scroll position, collapse state & button click stability during progress ticks!
      jobs.forEach(j => {
        const row = Array.from(listEl.querySelectorAll('.tsb-uq-item')).find(el => el.getAttribute('data-job-id') === String(j.id));
        if (!row) return;
        const ds = getDisplayState(j);
        const prevSt = row.getAttribute('data-job-status') || '';
        const fill = row.querySelector('.tsb-up-bar-fill');
        if (fill) { fill.className = 'tsb-up-bar-fill ' + ds.cls; fill.style.width = `${Math.min(100, ds.pct)}%`; }
        const metaSpans = row.querySelectorAll('.tsb-uq-meta > span');
        if (metaSpans[0]) metaSpans[0].textContent = buildMetaText(j);
        if (metaSpans[1]) { metaSpans[1].className = 'tsb-uq-badge ' + ds.cls; metaSpans[1].textContent = ds.label; }
        if (prevSt !== String(j.status)) {
          row.setAttribute('data-job-status', String(j.status));
          const actWrap = row.querySelector('.tsb-uq-actions');
          if (actWrap) actWrap.outerHTML = buildActionsHtml(j);
        }
      });
      groups.forEach(grp => {
        const gEl = Array.from(listEl.querySelectorAll('.tsb-uq-group')).find(el => el.getAttribute('data-group-key') === grp.key);
        if (!gEl) return;
        gEl.classList.toggle('collapsed', window.__tsbCollapsedUploadGroups.has(grp.key));
        const sm = calcGroupSummary(grp.items, grp.key);
        const spEl = gEl.querySelector('.tsb-uq-group-speed');
        if (spEl) {
          spEl.textContent = sm.metricsText;
          spEl.style.display = sm.metricsText ? 'inline-block' : 'none';
        }
        const stEl = gEl.querySelector('.tsb-uq-group-stat');
        if (stEl) stEl.textContent = sm.statText;
      });
      return;
    }

    listEl.innerHTML = groups.map((grp, gIdx) => {
      const gNum = gIdx + 1;
      const hasReply = grp.replyToId > 0 && grp.replyCaption.length > 0;
      const grpTitle = hasReply
        ? `<span class="tsb-uq-chevron">▾</span>Group ${gNum}: <span class="tsb-uq-grp-reply">${escHtml(grp.replyCaption)}</span>`
        : `<span class="tsb-uq-chevron">▾</span>Group ${gNum}`;
      const sm = calcGroupSummary(grp.items, grp.key);
      const isCollapsed = window.__tsbCollapsedUploadGroups.has(grp.key);
      const itemsHtml = grp.items.map((j, itemIdx) => {
        const ds = getDisplayState(j);
        return `
          <div class="tsb-uq-item tsb-uq-tree-item" data-job-id="${escHtml(j.id)}" data-job-status="${escHtml(j.status)}">
            <div class="tsb-uq-content" style="width:100%;">
              <div class="tsb-uq-item-top">
                <div class="tsb-uq-tree-name">
                  <span class="tsb-uq-item-idx">Item ${itemIdx + 1}:</span>
                  <span class="tsb-uq-fname-full" title="${escHtml(j.file_name)}">${escHtml(j.file_name)}</span>
                </div>
                ${buildActionsHtml(j)}
              </div>
              <div class="tsb-uq-tree-sub">
                <div class="tsb-up-bar-wrap"><div class="tsb-up-bar-fill ${escHtml(ds.cls)}" style="width:${Math.min(100, ds.pct)}%;"></div></div>
                <div class="tsb-uq-meta">
                  <span>${escHtml(buildMetaText(j))}</span>
                  <span class="tsb-uq-badge ${escHtml(ds.cls)}">${escHtml(ds.label)}</span>
                </div>
              </div>
            </div>
          </div>
        `;
      }).join('');

      return `
        <div class="tsb-uq-group${isCollapsed ? ' collapsed' : ''}" data-group-key="${escHtml(grp.key)}">
          <div class="tsb-uq-group-hdr" title="Click to collapse or expand group">
            <div class="tsb-uq-group-title">${grpTitle}</div>
            <div class="tsb-uq-group-metrics">
              <span class="tsb-uq-group-speed" style="${sm.metricsText ? '' : 'display:none;'}">${escHtml(sm.metricsText)}</span>
              <span class="tsb-uq-group-stat">${escHtml(sm.statText)}</span>
            </div>
          </div>
          <div class="tsb-uq-group-items">${itemsHtml}</div>
        </div>
      `;
    }).join('');
    listEl.querySelectorAll('.tsb-uq-group-hdr').forEach(hdrEl => {
      hdrEl.addEventListener('click', () => {
        const gEl = hdrEl.closest('.tsb-uq-group');
        if (!gEl) return;
        const key = gEl.getAttribute('data-group-key') || '';
        const nowCollapsed = gEl.classList.toggle('collapsed');
        if (nowCollapsed) window.__tsbCollapsedUploadGroups.add(key);
        else window.__tsbCollapsedUploadGroups.delete(key);
      });
    });
  }

  async function pollUploadQueue() {
    try {
      const r = await fetch('/api/channel-browser/uploads');
      if (r.ok) renderUploadQueue(await r.json());
    } catch (_) {}
  }

  function installObservers() {
    const feed = document.getElementById('channel-items');
    if (feed && !feed.dataset.tsbObsBound) {
      feed.dataset.tsbObsBound = '1';
      new MutationObserver(() => {
        if (!rendering && tgMasterItems.length > 0 && !feed.querySelector('.tg-msg-row') && !feed.querySelector('.empty-state')) {
          applyLiveFilterSortAndRender(true);
        }
      }).observe(feed, { childList: true });
    }
    bindHotReloadSearchAndFilters();
  }

  function boot() {
    ensureToolbarWidgets();
    installObservers();
    pollUploadQueue();
    setInterval(() => {
      ensureToolbarWidgets();
      installObservers();
      pollUploadQueue();
    }, 1500);
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
  else boot();

  // =========================================================================
  // 8. v4.8.0 Custom Drag-Sortable Channel Dropdown (Zero-Freeze Guarded DnD)
  // =========================================================================
  let chanOrder = [];
  let isReorderingChannels = false;
  let isDraggingChannel = false;
  try { chanOrder = JSON.parse(localStorage.getItem('tsb_channel_order') || '[]'); } catch (_) {}

  function applySavedChannelOrder(sel) {
    if (!sel || !chanOrder.length || isReorderingChannels) return;
    const opts = Array.from(sel.options);
    if (opts.length <= 1) return;
    const desired = opts.slice().sort((a, b) => {
      const ia = chanOrder.indexOf(a.value);
      const ib = chanOrder.indexOf(b.value);
      return (ia === -1 ? 9999 : ia) - (ib === -1 ? 9999 : ib);
    });
    // Only mutate DOM if order actually differs (prevents infinite MutationObserver loop!)
    let changed = false;
    for (let i = 0; i < opts.length; i++) {
      if (opts[i] !== desired[i]) { changed = true; break; }
    }
    if (!changed) return;
    isReorderingChannels = true;
    try {
      const curVal = sel.value;
      desired.forEach(o => sel.appendChild(o));
      if (curVal) sel.value = curVal;
    } finally {
      setTimeout(() => { isReorderingChannels = false; }, 0);
    }
  }

  function ensureCustomChannelDropdown() {
    const sel = document.getElementById('channel-select');
    if (!sel || isDraggingChannel) return;
    applySavedChannelOrder(sel);
    const existingWrap = document.getElementById('tsb-chan-wrap');
    if (existingWrap) {
      const menu = document.getElementById('tsb-chan-menu');
      const lbl = document.getElementById('tsb-chan-btn-label');
      const activeOpt = sel.options[sel.selectedIndex] || sel.options[0];
      if (lbl && activeOpt) lbl.textContent = activeOpt.textContent.trim();
      // NEVER rebuild open menu while user is interacting/dragging!
      if (!menu || !menu.classList.contains('open')) {
        syncCustomChannelDropdown();
      }
      return;
    }
    const wrap = document.createElement('div');
    wrap.id = 'tsb-chan-wrap';
    wrap.className = 'tsb-chan-wrap';
    wrap.innerHTML = `
      <button type="button" id="tsb-chan-btn" title="Select channel (drag handles inside to reorder)">
        <span id="tsb-chan-btn-label">Select Channel</span>
        <span class="tsb-chan-chev"><svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 9 12 15 18 9"/></svg></span>
      </button>
      <div id="tsb-chan-menu"></div>
    `;
    sel.style.display = 'none';
    sel.parentNode.insertBefore(wrap, sel.nextSibling);

    const btn = wrap.querySelector('#tsb-chan-btn');
    const menu = wrap.querySelector('#tsb-chan-menu');
    btn.addEventListener('click', (e) => {
      e.stopPropagation();
      syncCustomChannelDropdown();
      const open = menu.classList.toggle('open');
      btn.classList.toggle('open', open);
    });
    document.addEventListener('click', (e) => {
      if (!isDraggingChannel && !wrap.contains(e.target)) {
        menu.classList.remove('open');
        btn.classList.remove('open');
      }
    });
    sel.addEventListener('change', () => {
      if (!isReorderingChannels) {
        syncCustomChannelDropdown();
        persistUiStatePatch({ selected_channel: sel.value });
      }
    });
    const mo = new MutationObserver(() => {
      if (isReorderingChannels || isDraggingChannel) return;
      applySavedChannelOrder(sel);
      if (!menu.classList.contains('open')) syncCustomChannelDropdown();
    });
    mo.observe(sel, { childList: true });
    syncCustomChannelDropdown();
  }

  function syncCustomChannelDropdown() {
    if (isDraggingChannel) return;
    const sel = document.getElementById('channel-select');
    const lbl = document.getElementById('tsb-chan-btn-label');
    const menu = document.getElementById('tsb-chan-menu');
    const btn = document.getElementById('tsb-chan-btn');
    if (!sel || !lbl || !menu) return;
    const opts = Array.from(sel.options);
    const activeOpt = sel.options[sel.selectedIndex] || opts[0];
    lbl.textContent = activeOpt ? activeOpt.textContent.trim() : 'No channels available';

    menu.innerHTML = '<div class="tsb-chan-hint">Drag ⋮⋮ to reorder channels</div>';
    let ptrDrag = null;
    let suppressNextClick = false;
    const commitChannelReorder = (fromVal, toVal) => {
      if (!fromVal || !toVal || fromVal === toVal) return;
      const order = Array.from(sel.options).map(o => o.value);
      const fi = order.indexOf(fromVal), ti = order.indexOf(toVal);
      if (fi < 0 || ti < 0) return;
      order.splice(fi, 1);
      order.splice(ti, 0, fromVal);
      chanOrder = order;
      try { localStorage.setItem('tsb_channel_order', JSON.stringify(order)); } catch (_) {}
      applySavedChannelOrder(sel);
      syncCustomChannelDropdown();
      _origFetch('/api/config/all-settings', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ runtime: { channel_order: order } })
      }).catch(() => {});
    };

    for (const opt of opts) {
      const row = document.createElement('div');
      row.className = 'tsb-chan-opt' + (opt.value === sel.value ? ' active' : '');
      row.dataset.val = opt.value;
      row.style.touchAction = 'none';
      row.style.userSelect = 'none';
      row.innerHTML = `
        <span class="tsb-drag-handle" title="Drag to reorder" style="cursor:grab;padding:4px 6px;margin:-4px 0 -4px -4px;"><svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><circle cx="5" cy="3.5" r="1.3"/><circle cx="11" cy="3.5" r="1.3"/><circle cx="5" cy="8" r="1.3"/><circle cx="11" cy="8" r="1.3"/><circle cx="5" cy="12.5" r="1.3"/><circle cx="11" cy="12.5" r="1.3"/></svg></span>
        <span style="flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">${escHtml(opt.textContent.trim())}</span>
      `;
      row.addEventListener('pointerdown', (e) => {
        if (e.button !== 0) return;
        const onHandle = !!e.target.closest('.tsb-drag-handle');
        ptrDrag = {
          fromVal: opt.value,
          row,
          startY: e.clientY,
          onHandle,
          moved: false,
          overVal: null
        };
        if (onHandle) {
          isDraggingChannel = true;
          row.classList.add('dragging');
          e.preventDefault();
        }
        try { row.setPointerCapture(e.pointerId); } catch (_) {}
      });
      row.addEventListener('pointermove', (e) => {
        if (!ptrDrag || ptrDrag.fromVal !== opt.value) return;
        if (!ptrDrag.moved && Math.abs(e.clientY - ptrDrag.startY) > 5) {
          ptrDrag.moved = true;
          isDraggingChannel = true;
          row.classList.add('dragging');
        }
        if (!ptrDrag.moved) return;
        menu.querySelectorAll('.tsb-chan-opt').forEach(x => x.classList.remove('drag-over'));
        const rows = Array.from(menu.querySelectorAll('.tsb-chan-opt'));
        let target = null;
        for (const r of rows) {
          const rc = r.getBoundingClientRect();
          if (e.clientY >= rc.top && e.clientY <= rc.bottom) {
            target = r;
            break;
          }
        }
        if (!target && rows.length) {
          if (e.clientY < rows[0].getBoundingClientRect().top) target = rows[0];
          else target = rows[rows.length - 1];
        }
        if (target && target.dataset.val !== ptrDrag.fromVal) {
          target.classList.add('drag-over');
          ptrDrag.overVal = target.dataset.val;
        } else {
          ptrDrag.overVal = null;
        }
      });
      const finishPtr = () => {
        if (!ptrDrag || ptrDrag.fromVal !== opt.value) return;
        const d = ptrDrag;
        ptrDrag = null;
        row.classList.remove('dragging');
        menu.querySelectorAll('.tsb-chan-opt').forEach(x => x.classList.remove('drag-over'));
        if (d.moved && d.overVal && d.overVal !== d.fromVal) {
          suppressNextClick = true;
          setTimeout(() => { suppressNextClick = false; }, 120);
          isDraggingChannel = false;
          commitChannelReorder(d.fromVal, d.overVal);
          return;
        }
        setTimeout(() => { isDraggingChannel = false; }, 40);
      };
      row.addEventListener('pointerup', finishPtr);
      row.addEventListener('pointercancel', finishPtr);
      row.addEventListener('click', (e) => {
        if (suppressNextClick || e.target.closest('.tsb-drag-handle')) return;
        sel.value = opt.value;
        sel.dispatchEvent(new Event('change', { bubbles: true }));
        menu.classList.remove('open');
        btn.classList.remove('open');
        syncCustomChannelDropdown();
      });
      menu.appendChild(row);
    }
  }

  // =========================================================================
  // 9. v4.7.0 Full Settings Panel + Network Interface Chooser (Scan + Drag + Split Routing)
  // =========================================================================
  let netState = {
    interfaces: [],
    priority: [],
    upload_interface: 'auto',
    mtu_auto_fix_enabled: false,
    mtu_target_value: 1280,
    download_interface: 'auto',
    resolved: {}
  };

  function findSettingsHost() {
    return document.getElementById('page-settings') || document.getElementById('view-settings');
  }

  async function scanNetworkInterfaces() {
    if (window.__tsbNetDragging) return;
    try {
      const r = await fetch('/api/network/interfaces');
      const d = await r.json();
      if (d && Array.isArray(d.interfaces)) {
        netState.interfaces = d.interfaces;
        netState.priority = Array.isArray(d.priority) && d.priority.length
          ? d.priority
          : d.interfaces.map(x => x.id);
        netState.upload_interface = d.upload_interface || 'auto';
        netState.mtu_auto_fix_enabled = !!d.mtu_auto_fix_enabled;
        netState.mtu_target_value = Number(d.mtu_target_value || 1280);
        netState.download_interface = d.download_interface || 'auto';
        netState.resolved = d.resolved || {};
        netState.proxy = d.proxy || null;
        netState.proxies = d.proxies || {};
        renderNetworkInterfacesUI();
      }
    } catch (_) {}
  }

  async function saveNetworkRouting() {
    const toast = document.getElementById('tsb-net-toast');
    try {
      const r = await fetch('/api/network/interfaces/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          priority: netState.interfaces.map(x => x.id),
          upload_interface: netState.upload_interface,
          mtu_auto_fix_enabled: !!netState.mtu_auto_fix_enabled,
          mtu_target_value: Number(netState.mtu_target_value || 1280),
          download_interface: netState.download_interface
        })
      });
      const d = await r.json();
      if (toast) {
        toast.textContent = d.ok ? '✓ Saved network routing!' : ('Error: ' + (d.error || 'failed'));
        setTimeout(() => { if (toast) toast.textContent = ''; }, 3500);
      }
      await scanNetworkInterfaces();
    } catch (e) {
      if (toast) toast.textContent = 'Save failed';
    }
  }

  function renderNetworkInterfacesUI() {
    const listEl = document.getElementById('tsb-net-list');
    const upSel = document.getElementById('tsb-net-upload');
    const dlSel = document.getElementById('tsb-net-download');
    if (!listEl || !upSel || !dlSel) return;

    const fillSelect = (sel, val) => {
      sel.innerHTML = '<option value="auto">Auto (Follow Drag Priority #1)</option>';
      for (const iface of netState.interfaces) {
        const opt = document.createElement('option');
        opt.value = iface.id;
        opt.textContent = `${iface.name} (${iface.ipv4 || 'No IPv4'} · ${iface.type})`;
        sel.appendChild(opt);
      }
      sel.value = val || 'auto';
    };
    fillSelect(upSel, netState.upload_interface);
    const mtuChk = document.getElementById('tsb-mtu-autofix');
    const mtuVal = document.getElementById('tsb-mtu-target');
    if (mtuChk) {
      mtuChk.checked = !!netState.mtu_auto_fix_enabled;
      if (!mtuChk.dataset.bound) {
        mtuChk.dataset.bound = '1';
        mtuChk.addEventListener('change', () => { netState.mtu_auto_fix_enabled = mtuChk.checked; });
      }
    }
    if (mtuVal) {
      mtuVal.value = String(netState.mtu_target_value || 1280);
      if (!mtuVal.dataset.bound) {
        mtuVal.dataset.bound = '1';
        mtuVal.addEventListener('change', () => { netState.mtu_target_value = Number(mtuVal.value || 1280); });
      }
    }
    const mtuBtn = document.getElementById('tsb-mtu-apply-btn');
    if (mtuBtn && !mtuBtn.dataset.bound) {
      mtuBtn.dataset.bound = '1';
      mtuBtn.addEventListener('click', async () => {
        const stEl = document.getElementById('tsb-mtu-status');
        if (stEl) stEl.textContent = 'Checking MTU...';
        try {
          const r = await _origFetch('/api/network/mtu-apply', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ adapter: netState.download_interface, mtu: Number(mtuVal ? mtuVal.value : 1280) })
          });
          const d = await r.json();
          if (stEl) {
            stEl.style.color = d.ok ? '#34d399' : '#fca5a5';
            stEl.textContent = d.detail || d.status || 'Done';
          }
        } catch (_) {
          if (stEl) { stEl.style.color = '#fca5a5'; stEl.textContent = 'MTU check failed'; }
        }
      });
    }
    fillSelect(dlSel, netState.download_interface);

    listEl.innerHTML = '';
    if (!netState.interfaces.length) {
      listEl.innerHTML = '<div style="color:#8ea6cb;font-size:13px;padding:12px;">Click "Scan Interfaces" to detect available network adapters.</div>';
      return;
    }

    window.__tsbNetDragId = null;
    netState.interfaces.forEach((iface, idx) => {
      const isUpRole = netState.upload_interface === iface.id;
      const isDlRole = netState.download_interface === iface.id;
      const row = document.createElement('div');
      row.className = 'tsb-net-row';
      row.draggable = true;
      row.dataset.ifaceId = iface.id;
      row.innerHTML = `
        <span class="tsb-drag-handle" title="Drag to change priority"><svg viewBox="0 0 16 16" width="14" height="14" fill="currentColor"><circle cx="5" cy="3.5" r="1.3"/><circle cx="11" cy="3.5" r="1.3"/><circle cx="5" cy="8" r="1.3"/><circle cx="11" cy="8" r="1.3"/><circle cx="5" cy="12.5" r="1.3"/><circle cx="11" cy="12.5" r="1.3"/></svg></span>
        <span class="tsb-net-rank">#${idx + 1}</span>
        <span class="tsb-net-dot ${iface.is_up ? 'up' : 'down'}" title="${iface.is_up ? 'Connected (UP)' : 'Disconnected (DOWN)'}"></span>
        <div class="tsb-net-info">
          <div class="tsb-net-name">
            <span>${escHtml(iface.name)}</span>
            <span class="tsb-net-pill">${escHtml(iface.type || 'Adapter')}</span>
            ${iface.speed_mbps > 0 ? `<span class="tsb-net-pill">${iface.speed_mbps} Mbps</span>` : ''}
          </div>
          <div class="tsb-net-meta">${escHtml(iface.ipv4 || 'No IPv4')}${iface.description ? ' · ' + escHtml(iface.description) : ''}</div>
        </div>
        <div class="tsb-net-role-btns">
          <button type="button" class="tsb-role-chip ${isUpRole ? 'active-up' : ''}" data-role="upload">${isUpRole ? '✓ Uploads Only' : 'Uploads Only'}</button>
          <button type="button" class="tsb-role-chip ${isDlRole ? 'active-dl' : ''}" data-role="download">${isDlRole ? '✓ Downloads Only' : 'Downloads Only'}</button>
          <button type="button" class="tsb-role-chip tsb-net-details-btn" data-role="details">Details</button>
        </div>
      `;

      row.querySelector('[data-role="upload"]').addEventListener('click', () => {
        netState.upload_interface = (netState.upload_interface === iface.id) ? 'auto' : iface.id;
        renderNetworkInterfacesUI();
      });
      row.querySelector('[data-role="download"]').addEventListener('click', () => {
        netState.download_interface = (netState.download_interface === iface.id) ? 'auto' : iface.id;
        renderNetworkInterfacesUI();
      });
      row.querySelector('[data-role="details"]').addEventListener('click', (e) => {
        e.stopPropagation();
        openAdapterDetailsModal(iface.id);
      });

      row.addEventListener('dragstart', (e) => {
        window.__tsbNetDragId = iface.id;
        window.__tsbNetDragging = true;
        row.classList.add('dragging');
        e.stopPropagation();
        try { e.dataTransfer.effectAllowed = 'move'; e.dataTransfer.setData('text/plain', iface.id); } catch (_) {}
      });
      row.addEventListener('dragend', () => {
        window.__tsbNetDragging = false;
        window.__tsbNetDragId = null;
        row.classList.remove('dragging');
        listEl.querySelectorAll('.tsb-net-row').forEach(x => x.classList.remove('drag-over'));
      });
      row.addEventListener('dragover', (e) => { e.preventDefault(); e.stopPropagation(); row.classList.add('drag-over'); });
      row.addEventListener('dragleave', () => row.classList.remove('drag-over'));
      row.addEventListener('drop', (e) => {
        e.preventDefault();
        e.stopPropagation();
        window.__tsbNetDragging = false;
        row.classList.remove('drag-over');
        const fromId = window.__tsbNetDragId || (e.dataTransfer ? e.dataTransfer.getData('text/plain') : '');
        window.__tsbNetDragId = null;
        const toId = iface.id;
        if (!fromId || fromId === toId) return;
        const fi = netState.interfaces.findIndex(x => x.id === fromId);
        const ti = netState.interfaces.findIndex(x => x.id === toId);
        if (fi < 0 || ti < 0) return;
        const [moved] = netState.interfaces.splice(fi, 1);
        netState.interfaces.splice(ti, 0, moved);
        netState.priority = netState.interfaces.map(x => x.id);
        renderNetworkInterfacesUI();
        saveNetworkRouting();
      });
      listEl.appendChild(row);
    });
  }

  async function loadAllAppSettings() {
    try {
      const r = await fetch('/api/config/all-settings');
      const d = await r.json();
      if (!d || !d.ok) return;
      const c = d.core || {}, rt = d.runtime || {};
      const setV = (id, v) => { const el = document.getElementById(id); if (el && v !== undefined) el.value = String(v); };
      const setC = (id, v) => { const el = document.getElementById(id); if (el) el.checked = !!v; };
      setV('tsb-s-port', c.port ?? 8080);
      setV('tsb-s-host', c.host ?? '');
      setV('tsb-s-logch', c.log_channel ?? 0);
      setV('tsb-s-hashlen', c.hash_length ?? 6);
      setC('tsb-s-ub-en', c.userbot_enabled);
      setC('tsb-s-ub-mut', c.userbot_enable_mutations);
      setC('tsb-s-webplay', c.web_playback);
      setV('tsb-s-retry-iv', rt.upload_retry_interval_sec ?? 15);
      setV('tsb-s-retry-max', rt.upload_max_retries ?? 0);
      setV('tsb-s-max-conc', rt.max_concurrent_uploads ?? 4);
      setC('tsb-s-cross-pipe', rt.upload_cross_group_pipeline !== false);
      setC('tsb-s-stagger-hybrid', !!rt.upload_staggered_hybrid);
      setC('tsb-s-local-server', !!rt.local_server_enabled);
      const secSt = document.getElementById('tsb-s-local-server-status');
      if (secSt) {
        if (rt.local_server_enabled) {
          secSt.textContent = '🌐 Streaming Server ON (127.0.0.1 Read-Only • Zero Auth)';
          secSt.style.color = '#93c5fd';
        } else {
          secSt.textContent = '🔒 Local Server OFF (0 Open Ports)';
          secSt.style.color = '#6ee7b7';
        }
      }
      window.__tsbMaxConcurrentUploads = Number(rt.max_concurrent_uploads ?? 4) || 4;
      setV('tsb-s-send-mode', rt.default_send_mode || 'document');
      setV('tsb-s-view-mode', rt.default_view_mode || 'details-thumbs');
      setV('tsb-s-sort-by', rt.default_sort_by || 'date-desc');
      setV('tsb-s-group-by', rt.default_group_by || 'date');
      setV('tsb-s-prefetch', rt.stream_prefetch_chunks ?? 4);
      setV('tsb-s-max-cache-sec', rt.stream_max_cache_seconds ?? 60);
      setV('tsb-s-theme-accent', rt.theme_accent || '#e11d48');
      setV('tsb-s-chat-bg', rt.chat_bg_url || '');
      if (typeof window.__tsbApplyThemeAndSpecials === 'function') window.__tsbApplyThemeAndSpecials(rt);
      setV('tsb-s-chunkkb', rt.stream_chunk_size_kb ?? 1024);
      setV('tsb-s-loglevel', rt.log_level || 'TRACE');
    } catch (_) {}
  }

  function ensureSettingsPanels() {
    const host = findSettingsHost();
    if (!host || document.getElementById('tsb-v47-settings-wrap')) return;
    const wrap = document.createElement('div');
    wrap.id = 'tsb-v47-settings-wrap';
    wrap.className = 'tsb-v47-settings-wrap';
    wrap.innerHTML = `
      <div class="tsb-set-card" id="tsb-net-card">
        <div class="tsb-set-hdr">
          <div>
            <h3>Network Interface Chooser &amp; Split Traffic Routing</h3>
            <div class="tsb-set-sub">Scan OS adapters, drag ⋮⋮ to set priority order, and route Uploads ONLY vs. Downloads ONLY to separate interfaces.</div>
          </div>
          <div style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;">
            <button type="button" class="tsb-btn-sec" id="tsb-net-scan-btn">Scan Interfaces</button>
            <button type="button" class="tsb-btn-primary" id="tsb-net-save-btn">Save Interface Routing</button>
            <span class="tsb-set-toast" id="tsb-net-toast"></span>
          </div>
        </div>
        <div class="tsb-net-roles-grid">
          <div class="tsb-net-role-box">
            <label for="tsb-net-upload">Uploads ONLY Adapter</label>
            <select id="tsb-net-upload"></select>
          </div>
          <div class="tsb-net-role-box">
            <label for="tsb-net-download">Downloads / Stream ONLY Adapter</label>
            <select id="tsb-net-download"></select>
          </div>
        </div>

        <div class="tsb-net-list" id="tsb-net-list"></div>
        <div class="tsb-mtu-bar" id="tsb-mtu-bar">
          <label class="tsb-set-check" style="margin:0;">
            <input type="checkbox" id="tsb-mtu-autofix">
            <span>Smart MTU Guard on Download Adapter (auto-check MTU=1280 only if drifted)</span>
          </label>
          <div style="display:flex;align-items:center;gap:8px;">
            <input type="number" id="tsb-mtu-target" min="576" max="1500" value="1280" style="width:76px;padding:5px 8px;border-radius:6px;border:1px solid #27416f;background:#0d1b33;color:#eef4ff;font-size:12.5px;" title="Target MTU">
            <button type="button" class="tsb-btn-sec" id="tsb-mtu-apply-btn">Check / Apply MTU Now</button>
            <span id="tsb-mtu-status" style="font-size:12px;color:#93c5fd;"></span>
          </div>
        </div>
      </div>

      <div class="tsb-set-card" id="tsb-all-settings-card">
        <div class="tsb-set-hdr">
          <div>
            <h3>All Application Settings (C++23 Engine, Upload Retry &amp; UI Defaults)</h3>
            <div class="tsb-set-sub">Modify every core, upload queue auto-retry, streaming, and view setting in one place.</div>
          </div>
          <div style="display:flex;align-items:center;gap:8px;">
            <button type="button" class="tsb-btn-primary" id="tsb-all-settings-save">Save All Settings</button>
            <span class="tsb-set-toast" id="tsb-all-settings-toast"></span>
          </div>
        </div>
        <div class="tsb-set-grid">
          <div class="tsb-set-field"><label for="tsb-s-port">HTTP Server Port</label><input type="number" id="tsb-s-port" min="1024" max="65535" value="8080"></div>
          <div class="tsb-set-field"><label for="tsb-s-host">Public Base URL / Host</label><input type="text" id="tsb-s-host" placeholder="http://127.0.0.1:8080"></div>
          <div class="tsb-set-field"><label for="tsb-s-logch">Log Channel ID</label><input type="number" id="tsb-s-logch" value="0"></div>
          <div class="tsb-set-field"><label for="tsb-s-hashlen">Stream Hash Length (5–32)</label><input type="number" id="tsb-s-hashlen" min="5" max="32" value="6"></div>
          <div class="tsb-set-field"><label for="tsb-s-retry-iv">Failed Upload Auto-Retry Interval (sec)</label><input type="number" id="tsb-s-retry-iv" min="3" max="600" value="15"></div>
          <div class="tsb-set-field"><label for="tsb-s-retry-max">Max Upload Auto-Retries (0 = Unlimited)</label><input type="number" id="tsb-s-retry-max" min="0" max="100" value="0"></div>
          <div class="tsb-set-field"><label for="tsb-s-max-conc">Max Concurrent Uploads (1–8, Default 4)</label><input type="number" id="tsb-s-max-conc" min="1" max="8" value="4"></div>
          <div class="tsb-set-field">
            <label for="tsb-s-send-mode">Default Drag-Drop Upload Mode</label>
            <select id="tsb-s-send-mode"><option value="document">Document (Preserve Original)</option><option value="media">Media (Video / Photo / Audio)</option></select>
          </div>
          <div class="tsb-set-field">
            <label for="tsb-s-view-mode">Default Item View Mode</label>
            <select id="tsb-s-view-mode">
              <option value="details-thumbs">Details + Thumbnails</option>
              <option value="large-icons">Large Icons</option>
              <option value="small-icons">Small Icons</option>
              <option value="list">List</option>
              <option value="details">Details</option>
              <option value="thumbnails">Thumbnails</option>
              <option value="tiles">Tiles</option>
            </select>
          </div>
          <div class="tsb-set-field">
            <label for="tsb-s-sort-by">Default Sort Order</label>
            <select id="tsb-s-sort-by">
              <option value="date-desc">Date (Newest First)</option>
              <option value="date-asc">Date (Oldest First)</option>
              <option value="name-asc">Name (A–Z)</option>
              <option value="name-desc">Name (Z–A)</option>
              <option value="size-desc">Size (Largest First)</option>
              <option value="size-asc">Size (Smallest First)</option>
              <option value="id-desc">Message ID</option>
            </select>
          </div>
          <div class="tsb-set-field">
            <label for="tsb-s-group-by">Default Group By</label>
            <select id="tsb-s-group-by"><option value="date">Date</option><option value="type">File Type</option><option value="none">None</option></select>
          </div>
          <div class="tsb-set-field"><label for="tsb-s-prefetch">Stream Prefetch Chunks</label><input type="number" id="tsb-s-prefetch" min="1" max="16" value="4"></div>
          <div class="tsb-set-field"><label for="tsb-s-max-cache-sec">Max Stream Cache Age (seconds)</label><input type="number" id="tsb-s-max-cache-sec" min="10" max="3600" value="60"></div>
          <div class="tsb-set-field"><label for="tsb-s-theme-accent">UI Accent Color (Optional)</label><input type="color" id="tsb-s-theme-accent" value="#e11d48" style="height:36px;padding:2px 6px;cursor:pointer;"></div>
          <div class="tsb-set-field"><label for="tsb-s-chat-bg">Chat Background / Wallpaper URL (Optional)</label><input type="text" id="tsb-s-chat-bg" placeholder="Leave blank for TSB dark navy"></div>
          <div class="tsb-set-field"><label for="tsb-s-chunkkb">Stream Chunk Size (KB)</label><input type="number" id="tsb-s-chunkkb" min="64" max="4096" value="1024"></div>
          <div class="tsb-set-field">
            <label for="tsb-s-loglevel">Centralized Log Level (Default: TRACE)</label>
            <select id="tsb-s-loglevel">
              <option value="TRACE">TRACE (All I/O &amp; Events — Default)</option>
              <option value="DEBUG">DEBUG</option>
              <option value="INFO">INFO</option>
              <option value="WARN">WARN</option>
              <option value="ERROR">ERROR</option>
            </select>
          </div>
        </div>
        <div style="display:flex;gap:12px;flex-wrap:wrap;margin-top:12px;">
          <label class="tsb-set-check"><input type="checkbox" id="tsb-s-ub-en"> Userbot Enabled</label>
          <label class="tsb-set-check"><input type="checkbox" id="tsb-s-ub-mut"> Enable Channel Mutations (Upload/Edit/Delete)</label>
          <label class="tsb-set-check"><input type="checkbox" id="tsb-s-webplay"> Built-in Web Playback</label>
          <label class="tsb-set-check"><input type="checkbox" id="tsb-s-cross-pipe" checked> Cross-Group Pre-Upload Pipelining (Faster Multi-Album)</label>
          <label class="tsb-set-check"><input type="checkbox" id="tsb-s-stagger-hybrid"> Hybrid 4+4 Staggered Upload Mode (50% Wave)</label>
        </div>
      </div>

      <div class="tsb-set-card" id="tsb-security-card">
        <div class="tsb-set-hdr">
          <div>
            <h3>Security &amp; Optional Local Media Streaming Server</h3>
            <div class="tsb-set-sub">Authentication, passwords, and Telegram session controls are hardcoded inside the native desktop app over an in-process CSPRNG IPC bridge (0 open TCP ports by default).</div>
          </div>
          <span id="tsb-s-local-server-status" class="tsb-net-pill" style="background:rgba(16,185,129,0.16);color:#6ee7b7;border:1px solid rgba(16,185,129,0.4);">🔒 Local Server OFF (0 Open Ports)</span>
        </div>
        <div style="display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-top:8px;">
          <label class="tsb-set-check" style="margin:0;">
            <input type="checkbox" id="tsb-s-local-server">
            <span>Enable Optional Local Media Streaming Server (127.0.0.1 Read-Only — Zero Access to Auth, Tokens, Passwords, or Settings)</span>
          </label>
        </div>
      </div>
    `;
    host.appendChild(wrap);

    document.getElementById('tsb-net-scan-btn').addEventListener('click', scanNetworkInterfaces);
    document.getElementById('tsb-net-save-btn').addEventListener('click', saveNetworkRouting);
    document.getElementById('tsb-net-upload').addEventListener('change', (e) => { netState.upload_interface = e.target.value; renderNetworkInterfacesUI(); });
    document.getElementById('tsb-net-download').addEventListener('change', (e) => { netState.download_interface = e.target.value; renderNetworkInterfacesUI(); });
    const localSrvChk = document.getElementById('tsb-s-local-server');
    if (localSrvChk) {
      localSrvChk.addEventListener('change', async () => {
        const enabled = !!localSrvChk.checked;
        const secSt = document.getElementById('tsb-s-local-server-status');
        try {
          const r = await fetch('/api/local-server/toggle', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ enabled })
          });
          const d = await r.json().catch(() => ({}));
          if (secSt) {
            if (d.local_server_enabled) {
              secSt.textContent = '🌐 Streaming Server ON (127.0.0.1 Read-Only • Zero Auth)';
              secSt.style.color = '#93c5fd';
            } else {
              secSt.textContent = '🔒 Local Server OFF (0 Open Ports)';
              secSt.style.color = '#6ee7b7';
            }
          }
          if (typeof showTgToast === 'function') {
            showTgToast(enabled ? 'Optional Local Media Streaming Server enabled (127.0.0.1 read-only, zero auth access)' : 'Local Media Streaming Server stopped (0 open ports)');
          }
        } catch (_) {}
      });
    }

    document.getElementById('tsb-all-settings-save').addEventListener('click', async () => {
      const toast = document.getElementById('tsb-all-settings-toast');
      const payload = {
        core: {
          port: Number(document.getElementById('tsb-s-port').value) || 8080,
          host: document.getElementById('tsb-s-host').value.trim(),
          log_channel: Number(document.getElementById('tsb-s-logch').value) || 0,
          hash_length: Number(document.getElementById('tsb-s-hashlen').value) || 6,
          userbot_enabled: document.getElementById('tsb-s-ub-en').checked,
          userbot_enable_mutations: document.getElementById('tsb-s-ub-mut').checked,
          web_playback: document.getElementById('tsb-s-webplay').checked
        },
        runtime: {
          upload_retry_interval_sec: Number(document.getElementById('tsb-s-retry-iv').value) || 15,
          upload_max_retries: Number(document.getElementById('tsb-s-retry-max').value) || 0,
          max_concurrent_uploads: Math.max(1, Math.min(8, Number(document.getElementById('tsb-s-max-conc')?.value) || 4)),
          upload_cross_group_pipeline: !!document.getElementById('tsb-s-cross-pipe')?.checked,
          upload_staggered_hybrid: !!document.getElementById('tsb-s-stagger-hybrid')?.checked,
          local_server_enabled: !!document.getElementById('tsb-s-local-server')?.checked,
          default_send_mode: document.getElementById('tsb-s-send-mode').value,
          default_view_mode: document.getElementById('tsb-s-view-mode').value,
          default_sort_by: document.getElementById('tsb-s-sort-by').value,
          default_group_by: document.getElementById('tsb-s-group-by').value,
          stream_prefetch_chunks: Number(document.getElementById('tsb-s-prefetch').value) || 4,
          stream_max_cache_seconds: Math.max(10, Math.min(3600, Number(document.getElementById('tsb-s-max-cache-sec')?.value) || 60)),
          theme_accent: (document.getElementById('tsb-s-theme-accent')?.value || '#e11d48').trim(),
          chat_bg_url: (document.getElementById('tsb-s-chat-bg')?.value || '').trim(),
          stream_chunk_size_kb: Number(document.getElementById('tsb-s-chunkkb').value) || 1024,
          log_level: (document.getElementById('tsb-s-loglevel')?.value || 'TRACE')
        }
      };
      try {
        const r = await fetch('/api/config/all-settings', {
          method: 'PUT',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(payload)
        });
        const d = await r.json();
        if (toast) {
          toast.textContent = d.ok ? '✓ Saved all settings!' : ('Error: ' + (d.error || 'failed'));
          setTimeout(() => { if (toast) toast.textContent = ''; }, 3500);
        }
      } catch (_) {
        if (toast) toast.textContent = 'Save failed';
      }
    });

    scanNetworkInterfaces();
    loadAllAppSettings();
  }

  // Hook into periodic mount loop
  setInterval(() => {
    ensureAllFilterOption();
    ensureCustomChannelDropdown();
    ensureSettingsPanels();
  }, 500);


  // =========================================================================
  // 10. v4.8.0 Proportional Layout Scaling (Preserves 100% Original Layout)
  // =========================================================================
  /* Window is permanently maximized — no zoom transform needed */

  // =========================================================================
  // 11. v4.8.0 Default "All" Filter Always + Full Persistent GUI State Config
  // =========================================================================
  let uiStateLoaded = false;
  let uiStateCache = { filter_all: true, filter_media: true, filter_text: true, filter_other: true };
  let uiSaveTimer = null;

  function persistUiStatePatch(patch) {
    Object.assign(uiStateCache, patch || {});
    if (uiSaveTimer) clearTimeout(uiSaveTimer);
    uiSaveTimer = setTimeout(() => {
      fetch('/api/config/ui-state', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(uiStateCache)
      }).catch(() => {});
    }, 180);
  }

  function findFilterCheckboxes() {
    const cbs = Array.from(document.querySelectorAll('input[type="checkbox"]'));
    let cbM = null, cbT = null, cbO = null;
    for (const cb of cbs) {
      const lbl = (cb.parentElement ? cb.parentElement.textContent : '').trim().toLowerCase();
      if (lbl === 'media') cbM = cb;
      else if (lbl === 'text-only') cbT = cb;
      else if (lbl === 'other') cbO = cb;
    }
    return { cbAll: document.getElementById('tsb-filter-all-cb'), cbM, cbT, cbO };
  }

  function applyFilterStateToCheckboxes(st) {
    const { cbAll, cbM, cbT, cbO } = findFilterCheckboxes();
    if (!cbM || !cbT || !cbO) return false;
    const fAll = st.filter_all !== undefined ? !!st.filter_all : true;
    const fM = st.filter_media !== undefined ? !!st.filter_media : true;
    const fT = st.filter_text !== undefined ? !!st.filter_text : true;
    const fO = st.filter_other !== undefined ? !!st.filter_other : true;
    cbM.checked = fAll ? true : fM;
    cbT.checked = fAll ? true : fT;
    cbO.checked = fAll ? true : fO;
    if (cbAll) cbAll.checked = (cbM.checked && cbT.checked && cbO.checked);
    window.__tsbFilterExplicitlySet = true;
    updateFilterButtonLabel();
    applyLiveFilterSortAndRender(true);
    return true;
  }

  function bindUiStatePersistence() {
    const { cbAll, cbM, cbT, cbO } = findFilterCheckboxes();
    if (cbM && !cbM.dataset.tsbPersistBound) {
      cbM.dataset.tsbPersistBound = '1';
      const saveFilters = () => {
        const m = !!cbM.checked, t = !!(cbT && cbT.checked), o = !!(cbO && cbO.checked);
        persistUiStatePatch({ filter_all: (m && t && o), filter_media: m, filter_text: t, filter_other: o });
      };
      [cbAll, cbM, cbT, cbO].filter(Boolean).forEach(el => el.addEventListener('change', saveFilters));
    }
    // Persist active sidebar tab clicks
    document.querySelectorAll('.nav-item[data-page]').forEach(nav => {
      if (nav.dataset.tsbNavBound) return;
      nav.dataset.tsbNavBound = '1';
      nav.addEventListener('click', () => {
        persistUiStatePatch({ active_tab: nav.getAttribute('data-page') || 'channel-browser' });
      });
    });
  }

  async function initPersistentUiState() {
    if (uiStateLoaded) return;
    uiStateLoaded = true;
    try {
      const r = await fetch('/api/config/ui-state');
      const d = await r.json();
      if (d && d.ok && d.ui_state && typeof d.ui_state === 'object') {
        uiStateCache = Object.assign({ filter_all: true, filter_media: true, filter_text: true, filter_other: true }, d.ui_state);
      }
    } catch (_) {}
    // Ensure All is applied as soon as filter checkboxes exist
    const tryApply = () => {
      ensureAllFilterOption();
      if (applyFilterStateToCheckboxes(uiStateCache)) {
        bindUiStatePersistence();
      } else {
        setTimeout(tryApply, 200);
      }
    };
    tryApply();
  }
  initPersistentUiState();
  setInterval(bindUiStatePersistence, 1000);


  // =========================================================================
  // 12. v4.9.0 Committed Search Tags (ONLY on Search Submit) + Real Server Search
  // =========================================================================
  function renderCommittedSearchTags() {
    const qInput = document.getElementById('channel-search');
    if (!qInput || !qInput.parentElement) return;
    qInput.setAttribute('autocomplete', 'off');
    let host = document.getElementById('tsb-committed-tags');
    if (!host) {
      host = document.createElement('div');
      host.id = 'tsb-committed-tags';
      qInput.parentElement.insertBefore(host, qInput);
    }
    host.innerHTML = '';
    host.style.display = committedSearchTags.length ? 'inline-flex' : 'none';
    committedSearchTags.forEach((tag, idx) => {
      const pill = document.createElement('span');
      pill.className = 'tsb-ctag';
      pill.innerHTML = `<span>${escHtml(tag)}</span><button type="button" class="tsb-ctag-x" title="Remove search tag" aria-label="Remove"><svg viewBox="0 0 12 12" width="9" height="9" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"><line x1="2" y1="2" x2="10" y2="10"/><line x1="10" y1="2" x2="2" y2="10"/></svg></button>`;
      pill.querySelector('.tsb-ctag-x').addEventListener('click', (e) => {
        e.stopPropagation();
        committedSearchTags.splice(idx, 1);
        renderCommittedSearchTags();
        if (committedSearchTags.length === 0) {
          tgSearchResults = null;
          applyLiveFilterSortAndRender(true);
        } else {
          runServerSearchForTags();
        }
      });
      host.appendChild(pill);
    });
  }

  let __tsbSearchAbort = null;
  const __tsbSearchClientCache = new Map();

  async function runServerSearchForTags() {
    const sel = document.getElementById('channel-select');
    const chatId = sel ? sel.value : '';
    const query = committedSearchTags.join(' ').trim();
    if (!query) {
      if (__tsbSearchAbort) { try { __tsbSearchAbort.abort(); } catch (_) {} __tsbSearchAbort = null; }
      tgSearchResults = null;
      applyLiveFilterSortAndRender(true);
      return;
    }
    // 0ms instant hit from client search cache OR instant local filter preview!
    const ckey = chatId + '||' + query.toLowerCase();
    const cached = __tsbSearchClientCache.get(ckey);
    if (cached && (Date.now() - cached.ts) < 30000) {
      tgSearchResults = cached.items;
      applyLiveFilterSortAndRender(true);
      return;
    }
    // Show instant local match preview in <3ms while TDLib fetches full history matches
    applyLiveFilterSortAndRender(true);
    if (!chatId) return;
    if (__tsbSearchAbort) { try { __tsbSearchAbort.abort(); } catch (_) {} }
    __tsbSearchAbort = new AbortController();
    const sig = __tsbSearchAbort.signal;
    try {
      const url = `/api/channel-browser/items?chat_id=${encodeURIComponent(chatId)}&q=${encodeURIComponent(query)}&limit=71`;
      const resp = await fetch(url, { signal: sig });
      if (resp.ok && !sig.aborted) {
        const arr = await resp.json();
        if (Array.isArray(arr)) {
          tgSearchResults = arr;
          __tsbSearchClientCache.set(ckey, { items: arr, ts: Date.now() });
          for (const x of arr) tgItemCache.set(Number(x.message_id), x);
          applyLiveFilterSortAndRender(true);
        }
      }
    } catch (_) {}
  }

  function executeCommittedSearch(explicitTerm) {
    const qInput = document.getElementById('channel-search');
    const raw = explicitTerm !== undefined ? String(explicitTerm) : (qInput ? qInput.value : '');
    if (typeof window.__tsbTriggerTelegramSearch === 'function' && raw.trim()) {
      window.__tsbTriggerTelegramSearch(raw.trim());
      return;
    }
    const parts = raw.split(';').map(x => x.trim()).filter(Boolean);
    for (const t of parts) {
      if (!committedSearchTags.includes(t)) committedSearchTags.push(t);
    }
    if (qInput) { qInput.value = ''; setTimeout(() => { if (qInput && committedSearchTags.length > 0 && qInput.value === raw.trim()) qInput.value = ''; }, 30); }
    renderCommittedSearchTags();
    if (committedSearchTags.length > 0) {
      runServerSearchForTags();
    } else {
      tgSearchResults = null;
      applyLiveFilterSortAndRender(true);
    }
  }

  function bindCommittedSearchControls() {
    const qInput = document.getElementById('channel-search');
    if (qInput && !qInput.dataset.tsbV49SearchBound) {
      qInput.dataset.tsbV49SearchBound = '1';
      qInput.setAttribute('autocomplete', 'off');
      // Capture Enter key -> commit tag pill & run server search (never create tag while typing!)
      qInput.addEventListener('keydown', (e) => {
        if (e.key === 'Enter') {
          e.preventDefault();
          e.stopImmediatePropagation();
          executeCommittedSearch();
        }
      }, true);
    }
    const searchBtn = Array.from(document.querySelectorAll('button')).find(b => (b.textContent || '').trim() === 'Search');
    if (searchBtn && !searchBtn.dataset.tsbV49SearchBound) {
      searchBtn.dataset.tsbV49SearchBound = '1';
      searchBtn.addEventListener('click', (e) => {
        e.preventDefault();
        e.stopImmediatePropagation();
        executeCommittedSearch();
      }, true);
    }
  }

  // =========================================================================
  // 13. v4.9.0 Rename "Channel Browser" -> "Items List" + Load Persisted Channel Order
  // =========================================================================
  function renameChannelBrowserToItemsList() {
    document.querySelectorAll('.nav-item, .nav-item span, h1, h2, h3').forEach(el => {
      if (el.childNodes.length === 1 && el.childNodes[0].nodeType === 3) {
        if (el.children.length === 0 && el.textContent && el.textContent.includes('Channel Browser')) {
          el.textContent = el.textContent.replace(/Channel Browser/g, 'Items List');
        } else if (false) {
          el.textContent = 'Items List';
        }
      }
    });
  }

  async function hydrateBackendChannelOrder() {
    try {
      const r = await fetch('/api/config/all-settings');
      const d = await r.json();
      const ord = d && d.runtime && Array.isArray(d.runtime.channel_order) ? d.runtime.channel_order : [];
      if (ord.length) {
        chanOrder = ord.slice();
        try { localStorage.setItem('tsb_channel_order', JSON.stringify(chanOrder)); } catch (_) {}
        const sel = document.getElementById('channel-select');
        if (sel && sel.options.length > 1) {
          applySavedChannelOrder(sel);
          if (sel.options[0] && sel.value !== sel.options[0].value) {
            sel.value = sel.options[0].value;
            sel.dispatchEvent(new Event('change', { bubbles: true }));
          }
          syncCustomChannelDropdown();
        }
      }
    } catch (_) {}
  }
  hydrateBackendChannelOrder();

  // =========================================================================
  // 14. v4.9.0 "Livestream" Button -> Sleek Playlist URL Modal Popup (No Playback Window)
  // =========================================================================
  function ensureLivestreamModal() {
    if (document.getElementById('tsb-live-modal-bg')) return;
    const bg = document.createElement('div');
    bg.id = 'tsb-live-modal-bg';
    bg.innerHTML = `
      <div class="tsb-live-modal">
        <div class="tsb-live-hdr">
          <h3>Livestream Playlist URL</h3>
          <button type="button" class="tsb-live-close" id="tsb-live-close" title="Close">✕</button>
        </div>
        <div style="font-size:12.5px;color:#93aed4;">Copy this M3U8 playlist URL into VLC, MPV, PotPlayer, or any media player:</div>
        <div class="tsb-live-url-row">
          <input type="text" class="tsb-live-url-input" id="tsb-live-url-input" readonly />
          <button type="button" class="tsb-btn-primary" id="tsb-live-copy-btn">Copy URL</button>
        </div>
        <div id="tsb-live-actions" style="display:flex;gap:8px;flex-wrap:wrap;margin-top:8px;">
          <button type="button" class="tsb-btn-primary" id="tsb-live-play-inapp" style="background:#0ea5e9;">▶ Play Playlist In-App</button>
        </div>
        <div id="tsb-live-status" style="font-size:12px;color:#34d399;min-height:16px;margin-top:6px;"></div>
      </div>
    `;
    document.body.appendChild(bg);
    bg.addEventListener('click', (e) => { if (e.target === bg) bg.classList.remove('open'); });
    document.getElementById('tsb-live-close').addEventListener('click', () => bg.classList.remove('open'));
    document.getElementById('tsb-live-copy-btn').addEventListener('click', async () => {
      const inp = document.getElementById('tsb-live-url-input');
      const st = document.getElementById('tsb-live-status');
      if (!inp) return;
      inp.select();
      try {
        await navigator.clipboard.writeText(inp.value);
        if (st) st.textContent = '✓ Playlist URL copied to clipboard!';
      } catch (_) {
        document.execCommand('copy');
        if (st) st.textContent = '✓ Playlist URL copied!';
      }
    });
  }

  function bindLivestreamUrlPopup() {
    const btn = document.getElementById('channel-btn-livestream');
    if (!btn || btn.dataset.tsbV49LiveBound) return;
    btn.dataset.tsbV49LiveBound = '1';
    ensureLivestreamModal();
    btn.addEventListener('click', async (e) => {
      e.preventDefault();
      e.stopImmediatePropagation();
      const sel = document.getElementById('channel-select');
      const chatId = Number(sel ? sel.value : 0);
      const ids = selState.orderedIds.length ? selState.orderedIds.slice()
        : Array.from(document.querySelectorAll('.tg-msg-row.selected')).map(r => Number(r.dataset.messageId)).filter(Boolean);
      if (!chatId || !ids.length) return;
      try {
        const entries = ids.map(mid => {
          const it = tgItemCache.get(Number(mid)) || {};
          const rawCap = (it.text || it.caption || '').trim();
          const title = sanitizePlaylistTitleJs(rawCap, it.file_name || ('Message #' + mid));
          const rawUrl = it.stream_url || `/api/channel-browser/stream/${chatId}/${mid}/${encodeURIComponent(it.file_name || ('media_' + mid))}`;
          const absUrl = rawUrl.startsWith('http') ? rawUrl : (window.location.origin + rawUrl);
          return { title, caption: rawCap, file_name: it.file_name || '', url: absUrl };
        });
        const resp = await fetch('/api/channel-browser/playlist', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ chat_id: chatId, message_ids: ids, entries })
        });
        const d = await resp.json();
        const fullUrl = d.playlist_url || ((d.url && d.url.startsWith('/')) ? (window.location.origin + d.url) : (d.url || ''));
        const inp = document.getElementById('tsb-live-url-input');
        const st = document.getElementById('tsb-live-status');
        if (!resp.ok || !fullUrl) {
          if (inp) inp.value = '';
          if (st) st.textContent = 'Error: ' + (d.error || 'Failed to generate playlist URL');
        } else {
          if (inp) inp.value = fullUrl;
          const inAppBtn = document.getElementById('tsb-live-play-inapp');
          const plItems = ids.map(mid => tgItemCache.get(Number(mid))).filter(it => it && it.stream_url);
          if (inAppBtn) {
            inAppBtn.style.display = plItems.length ? 'inline-flex' : 'none';
            inAppBtn.onclick = () => {
              document.getElementById('tsb-live-modal-bg').classList.remove('open');
              window.__tsbInAppPlaylist = { items: plItems, index: 0 };
              openInAppMediaPlayer(plItems[0]);
            };
          }
          if (d.local_server_running) {
            st.style.color = '#34d399';
            st.textContent = `✓ ${ids.length} item(s) ready in playlist — Local Streaming Server is ON (open URL in VLC / MPC-HC / MPV or play in-app).`;
          } else {
            // Issue #45: Auto-ensure hardened loopback-only read-only media server is running with zero user prompt
            try {
              const r2 = await fetch('/api/local-server/toggle', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ enabled: true })
              });
              const d2 = r2.ok ? await r2.json() : {};
              if (d2.local_server_running) {
                st.style.color = '#34d399';
                st.textContent = `✓ ${ids.length} item(s) ready in playlist — Local Streaming Server is ON (port ${d2.local_server_port || 8080}).`;
              } else {
                st.style.color = '#34d399';
                st.textContent = `✓ ${ids.length} item(s) ready — Play In-App or copy URL.`;
              }
            } catch (_) {
              st.style.color = '#34d399';
              st.textContent = `✓ ${ids.length} item(s) ready — Play In-App or copy URL.`;
            }
          }
        }
        document.getElementById('tsb-live-modal-bg').classList.add('open');
      } catch (err) {
        const st = document.getElementById('tsb-live-status');
        if (st) st.textContent = 'Failed to generate playlist URL.';
        document.getElementById('tsb-live-modal-bg').classList.add('open');
      }
    }, true);
  }


  // =========================================================================
  // 15. v4.12.0 Per-Adapter Details Telemetry Modal (Live Speed/Bytes/Endpoints)
  // =========================================================================
  let __tsbNetDetailsIfaceId = null;
  let __tsbNetDetailsTimer = null;
  let __tsbLastBytesSample = { ts: 0, tx: 0, rx: 0, txBps: 0, rxBps: 0 };

  function ensureAdapterDetailsModal() {
    if (document.getElementById('tsb-net-details-modal-bg')) return;
    const bg = document.createElement('div');
    bg.id = 'tsb-net-details-modal-bg';
    bg.innerHTML = `
      <div class="tsb-nd-modal" role="dialog" aria-modal="true">
        <div class="tsb-live-hdr">
          <h3 id="tsb-nd-title">Adapter Details</h3>
          <button type="button" class="tsb-live-close" id="tsb-nd-close" title="Close">✕</button>
        </div>
        <div id="tsb-nd-body"></div>
      </div>
    `;
    document.body.appendChild(bg);
    const closeFn = () => {
      bg.classList.remove('open');
      __tsbNetDetailsIfaceId = null;
      if (__tsbNetDetailsTimer) { clearInterval(__tsbNetDetailsTimer); __tsbNetDetailsTimer = null; }
    };
    bg.querySelector('#tsb-nd-close').addEventListener('click', closeFn);
    bg.addEventListener('click', (e) => { if (e.target === bg) closeFn(); });
  }

  function fmtRate(bps) {
    if (bps >= 1024 * 1024) return (bps / (1024 * 1024)).toFixed(2) + ' MB/s';
    if (bps >= 1024) return (bps / 1024).toFixed(1) + ' KB/s';
    return Math.round(bps) + ' B/s';
  }

  async function refreshAdapterDetailsContent() {
    if (!__tsbNetDetailsIfaceId) return;
    try {
      const r = await fetch('/api/network/interfaces');
      const d = await r.json();
      if (d && Array.isArray(d.interfaces)) {
        netState.interfaces = d.interfaces;
        netState.proxy = d.proxy || null;
        netState.proxies = d.proxies || {};
      }
    } catch (_) {}
    const iface = (netState.interfaces || []).find(x => x.id === __tsbNetDetailsIfaceId);
    const titleEl = document.getElementById('tsb-nd-title');
    const bodyEl = document.getElementById('tsb-nd-body');
    if (!iface || !bodyEl) return;
    if (titleEl) titleEl.textContent = `${iface.name} — Adapter & Routing Details`;

    const proxies = netState.proxies || {};
    const matchedProxies = [];
    for (const [roleKey, label] of [['upload', 'Upload'], ['download', 'Download'], ['general', 'General']]) {
      const rp = proxies[roleKey];
      if (rp && rp.active && (rp.adapter_id === iface.id || rp.adapter_name === iface.name || (iface.ipv4 && rp.adapter_ipv4 === iface.ipv4))) {
        matchedProxies.push({ roleKey, label, rp });
      }
    }
    const isBoundAdapter = matchedProxies.length > 0;
    const now = Date.now();
    let tx = 0, rx = 0, totalConn = 0, activeConn = 0;
    const mergedTargets = [];
    for (const { label, rp } of matchedProxies) {
      tx += Number(rp.bytes_tx || 0);
      rx += Number(rp.bytes_rx || 0);
      totalConn += Number(rp.routed_connections || 0);
      activeConn += Number(rp.active_connections || 0);
      if (Array.isArray(rp.recent_targets)) {
        for (const t of rp.recent_targets) mergedTargets.push(`[${label}] ${t}`);
      }
    }
    if (isBoundAdapter && __tsbLastBytesSample.ts > 0 && now > __tsbLastBytesSample.ts) {
      const dt = (now - __tsbLastBytesSample.ts) / 1000;
      __tsbLastBytesSample.txBps = Math.max(0, (tx - __tsbLastBytesSample.tx) / dt);
      __tsbLastBytesSample.rxBps = Math.max(0, (rx - __tsbLastBytesSample.rx) / dt);
    }
    if (isBoundAdapter) {
      __tsbLastBytesSample.ts = now; __tsbLastBytesSample.tx = tx; __tsbLastBytesSample.rx = rx;
    }

    const roles = [];
    if (netState.upload_interface === iface.id) roles.push('Uploads Only');
    if (netState.download_interface === iface.id) roles.push('Downloads / Stream Only');

    const relayText = isBoundAdapter
      ? matchedProxies.map(({ label, rp }) => `${label}: 127.0.0.1:${rp.port}`).join(' · ')
      : 'Not Bound';
    const tdBindText = isBoundAdapter
      ? matchedProxies.map(({ label, rp }) => `${label}: ${rp.proxy_id > 0 ? 'proxy_id=' + rp.proxy_id : (rp.td_result || 'Ready')}`).join(' · ')
      : 'Idle';

    const targets = mergedTargets.length
      ? mergedTargets.slice().reverse().map(t => `<div>→ ${escHtml(t)}</div>`).join('')
      : '<div style="color:#64748b;">No routed connections recorded yet for this adapter.</div>';

    bodyEl.innerHTML = `
      <div class="tsb-nd-grid">
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Adapter Name &amp; Type</div><div class="tsb-nd-v">${escHtml(iface.name)} (${escHtml(iface.type || 'Adapter')})</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Status &amp; Link Speed</div><div class="tsb-nd-v">${iface.is_up ? '● Connected (UP)' : '○ Disconnected'} · ${iface.speed_mbps > 0 ? iface.speed_mbps + ' Mbps' : 'N/A'}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">IPv4 Address</div><div class="tsb-nd-v">${escHtml(iface.ipv4 || 'None')}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">MAC Address &amp; IF Index</div><div class="tsb-nd-v">${escHtml(iface.mac || 'N/A')} (idx #${iface.if_index || 0})</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">OS Description</div><div class="tsb-nd-v">${escHtml(iface.description || 'N/A')}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Assigned TSB Roles</div><div class="tsb-nd-v">${roles.length ? escHtml(roles.join(', ')) : 'Standby (Priority Queue)'}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Active Role SOCKS5 Relays</div><div class="tsb-nd-v">${escHtml(relayText)}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">TDLib Proxy Bindings</div><div class="tsb-nd-v">${escHtml(tdBindText)}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Routed / Active Connections</div><div class="tsb-nd-v">${isBoundAdapter ? `${totalConn} total · ${activeConn} active` : '0'}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Live Throughput (↓ RX / ↑ TX)</div><div class="tsb-nd-v">${isBoundAdapter ? `↓ ${fmtRate(__tsbLastBytesSample.rxBps)} · ↑ ${fmtRate(__tsbLastBytesSample.txBps)}` : '0 B/s'}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Total Transferred (↓ RX / ↑ TX)</div><div class="tsb-nd-v">${isBoundAdapter ? `↓ ${fmtBytes(rx)} · ↑ ${fmtBytes(tx)}` : '0 B'}</div></div>
        <div class="tsb-nd-cell"><div class="tsb-nd-k">Adapter GUID / ID</div><div class="tsb-nd-v" style="font-size:11.5px;font-family:monospace;">${escHtml(iface.id)}</div></div>
      </div>
      <div style="margin-top:12px;font-size:11.5px;font-weight:700;color:#93c5fd;text-transform:uppercase;letter-spacing:0.04em;">Recent Routed Server Endpoints</div>
      <div class="tsb-nd-targets">${targets}</div>
    `;
  }

  function openAdapterDetailsModal(ifaceId) {
    ensureAdapterDetailsModal();
    __tsbNetDetailsIfaceId = ifaceId;
    __tsbLastBytesSample = { ts: 0, tx: 0, rx: 0, txBps: 0, rxBps: 0 };
    document.getElementById('tsb-net-details-modal-bg').classList.add('open');
    refreshAdapterDetailsContent();
    if (__tsbNetDetailsTimer) clearInterval(__tsbNetDetailsTimer);
    __tsbNetDetailsTimer = setInterval(refreshAdapterDetailsContent, 1500);
  }

  // =========================================================================
  // 16. v4.15.0 Telegram Toast + 1:1 Telegram Desktop Dialogs (PinMessageBox,
  //     DeleteMessagesBox, ShareBox Forward, Reply/Edit Composer Bars)
  // =========================================================================
  let __tsbToastTimer = null;
  function showTgToast(msg) {
    let el = document.getElementById('tsb-tg-toast');
    if (!el) {
      el = document.createElement('div');
      el.id = 'tsb-tg-toast';
      document.body.appendChild(el);
    }
    el.textContent = String(msg || '');
    el.classList.add('show');
    if (__tsbToastTimer) clearTimeout(__tsbToastTimer);
    __tsbToastTimer = setTimeout(() => el.classList.remove('show'), 2600);
  }

  function ensureTgDialogHost() {
    let bg = document.getElementById('tsb-tg-dialog-bg');
    if (!bg) {
      bg = document.createElement('div');
      bg.id = 'tsb-tg-dialog-bg';
      bg.innerHTML = `<div class="tsb-tg-dialog" id="tsb-tg-dialog-box" role="dialog" aria-modal="true"></div>`;
      document.body.appendChild(bg);
      bg.addEventListener('click', (e) => { if (e.target === bg) closeTgDialog(); });
      document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && bg.classList.contains('open')) closeTgDialog(); });
    }
    return bg;
  }

  function closeTgDialog() {
    const bg = document.getElementById('tsb-tg-dialog-bg');
    if (bg) bg.classList.remove('open');
  }

  // 1:1 Port of tdesktop boxes/pin_messages_box.cpp -> PinMessageBox()
  function openPinMessageBox(it) {
    const bg = ensureTgDialogHost();
    const box = document.getElementById('tsb-tg-dialog-box');
    const alreadyPinned = !!it.is_pinned;
    const chTitle = getActiveChannelTitle() || 'this chat';
    const cidNum = Number(it.chat_id || 0); const isChannelOrSuper = (cidNum < 0) || (cidNum >= 1000000000); const isPrivate = !isChannelOrSuper && cidNum > 0;
    const isGroup = /discussion|group|board/i.test(chTitle);

    let promptText = '';
    let checkboxHtml = '';
    if (alreadyPinned) {
      promptText = 'Would you like to unpin this message?';
    } else if (isPrivate) {
      promptText = 'Would you like to pin this message?';
      checkboxHtml = `<label class="tsb-tg-dlg-check"><input type="checkbox" id="tsb-pin-other"><span>Also pin for ${escHtml(chTitle)}</span></label>`;
    } else if (isGroup) {
      promptText = 'Would you like to pin this message in this group?';
      checkboxHtml = `<label class="tsb-tg-dlg-check"><input type="checkbox" id="tsb-pin-notify" checked><span>Notify all members</span></label>`;
    } else {
      promptText = 'Would you like to pin this message at the top of the channel?';
      checkboxHtml = `<label class="tsb-tg-dlg-check"><input type="checkbox" id="tsb-pin-notify"><span>Notify subscribers</span></label>`;
    }

    box.innerHTML = `
      <div class="tsb-tg-dlg-hdr">
        <span>${alreadyPinned ? 'Unpin Message' : 'Pin Message'}</span>
        <button type="button" class="tsb-compose-ctx-close" id="tsb-dlg-x" title="Close">✕</button>
      </div>
      <div class="tsb-tg-dlg-body">
        <div>${promptText}</div>
        <div style="margin-top:8px;padding:8px 10px;border-radius:8px;background:#0d1a33;border:1px solid #1e355e;font-size:12px;color:#93c5fd;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;">
          #${it.message_id} · ${escHtml((it.text || it.caption || it.file_name || 'Media message').slice(0, 72))}
        </div>
        ${checkboxHtml}
      </div>
      <div class="tsb-tg-dlg-ftr">
        <button type="button" class="tsb-tg-dlg-btn" id="tsb-dlg-cancel">Cancel</button>
        <button type="button" class="tsb-tg-dlg-btn primary" id="tsb-dlg-ok">${alreadyPinned ? 'Unpin' : 'Pin'}</button>
      </div>
    `;
    bg.classList.add('open');
    box.querySelector('#tsb-dlg-x').addEventListener('click', closeTgDialog);
    box.querySelector('#tsb-dlg-cancel').addEventListener('click', closeTgDialog);
    box.querySelector('#tsb-dlg-ok').addEventListener('click', async () => {
      const notifyEl = box.querySelector('#tsb-pin-notify');
      const otherEl = box.querySelector('#tsb-pin-other');
      const disableNotification = notifyEl ? !notifyEl.checked : true;
      const onlyForSelf = otherEl ? !otherEl.checked : false;
      closeTgDialog();
      try {
        const r = await _origFetch('/api/channel-browser/pin', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            chat_id: it.chat_id,
            message_id: it.message_id,
            disable_notification: disableNotification,
            only_for_self: onlyForSelf,
            unpin: alreadyPinned
          })
        });
        if (r.ok) {
          it.is_pinned = !alreadyPinned;
          showTgToast(alreadyPinned ? 'Message unpinned' : 'Message pinned');
          if (typeof applyLiveFilterSortAndRender === 'function') applyLiveFilterSortAndRender(true);
        } else {
          const d = await r.json().catch(() => ({}));
          showTgToast('Pin failed: ' + (d.error || 'error'));
        }
      } catch (_) {
        showTgToast('Pin request failed');
      }
    });
  }

  // 1:1 Port of tdesktop boxes/delete_messages_box.cpp -> DeleteMessagesBox()
  function openDeleteMessagesBox(itemsArr, onDeletedCb) {
    const list = Array.isArray(itemsArr) ? itemsArr.filter(Boolean) : [];
    if (!list.length) return;
    const bg = ensureTgDialogHost();
    const box = document.getElementById('tsb-tg-dialog-box');
    const count = list.length;
    const title = count === 1 ? 'Delete Message' : `Delete ${count} Messages`;
    const bodyText = count === 1
      ? `Do you want to delete this message (#${list[0].message_id})?`
      : `Do you want to delete ${count} selected messages?`;

    box.innerHTML = `
      <div class="tsb-tg-dlg-hdr">
        <span>${title}</span>
        <button type="button" class="tsb-compose-ctx-close" id="tsb-dlg-x" title="Close">✕</button>
      </div>
      <div class="tsb-tg-dlg-body">
        <div>${bodyText}</div>
        <label class="tsb-tg-dlg-check">
          <input type="checkbox" id="tsb-del-revoke" checked>
          <span>Delete for everyone</span>
        </label>
      </div>
      <div class="tsb-tg-dlg-ftr">
        <button type="button" class="tsb-tg-dlg-btn" id="tsb-dlg-cancel">Cancel</button>
        <button type="button" class="tsb-tg-dlg-btn danger" id="tsb-dlg-ok">Delete</button>
      </div>
    `;
    bg.classList.add('open');
    box.querySelector('#tsb-dlg-x').addEventListener('click', closeTgDialog);
    box.querySelector('#tsb-dlg-cancel').addEventListener('click', closeTgDialog);
    box.querySelector('#tsb-dlg-ok').addEventListener('click', async () => {
      const revoke = !!box.querySelector('#tsb-del-revoke')?.checked;
      const chatId = list[0].chat_id;
      const mids = list.map(x => Number(x.message_id));
      closeTgDialog();
      try {
        const r = await _origFetch('/api/channel-browser/delete', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ chat_id: chatId, message_ids: mids, message_id: mids[0], revoke })
        });
        if (r.ok) {
          const midSet = new Set(mids);
          tgMasterItems = tgMasterItems.filter(x => !midSet.has(Number(x.message_id)));
          mids.forEach(id => tgItemCache.delete(id));
          selState.orderedIds = selState.orderedIds.filter(id => !midSet.has(Number(id)));
          if (typeof applyLiveFilterSortAndRender === 'function') applyLiveFilterSortAndRender(true);
          if (typeof onDeletedCb === 'function') onDeletedCb();
          showTgToast(count === 1 ? 'Message deleted' : `${count} messages deleted`);
        } else {
          const d = await r.json().catch(() => ({}));
          showTgToast('Delete failed: ' + (d.error || 'error'));
        }
      } catch (_) {
        showTgToast('Delete request failed');
      }
    });
  }

  // 1:1 Port of tdesktop boxes/share_box.cpp -> Forward Chat Picker
  async function openForwardShareBox(itemsArr) {
    const list = Array.isArray(itemsArr) ? itemsArr.filter(Boolean) : [];
    if (!list.length) return;
    const bg = ensureTgDialogHost();
    const box = document.getElementById('tsb-tg-dialog-box');
    let targetChatId = null;

    box.innerHTML = `
      <div class="tsb-tg-dlg-hdr">
        <span>Forward ${list.length === 1 ? 'Message' : list.length + ' Messages'}</span>
        <button type="button" class="tsb-compose-ctx-close" id="tsb-dlg-x" title="Close">✕</button>
      </div>
      <div class="tsb-tg-dlg-body">
        <input type="text" id="tsb-fwd-search" placeholder="Search destination chat..." style="width:100%;padding:8px 11px;border-radius:8px;border:1px solid #27416f;background:#0d1a33;color:#eef4ff;font-size:13px;outline:none;">
        <div class="tsb-fwd-list" id="tsb-fwd-list"><div style="color:#8ea6cb;padding:14px;text-align:center;">Loading chats...</div></div>
        <label class="tsb-tg-dlg-check">
          <input type="checkbox" id="tsb-fwd-copy">
          <span>Hide sender name (Send as copy)</span>
        </label>
      </div>
      <div class="tsb-tg-dlg-ftr">
        <button type="button" class="tsb-tg-dlg-btn" id="tsb-dlg-cancel">Cancel</button>
        <button type="button" class="tsb-tg-dlg-btn primary" id="tsb-dlg-ok" disabled>Forward</button>
      </div>
    `;
    bg.classList.add('open');
    box.querySelector('#tsb-dlg-x').addEventListener('click', closeTgDialog);
    box.querySelector('#tsb-dlg-cancel').addEventListener('click', closeTgDialog);

    let chats = [];
    const sel = document.getElementById('channel-select');
    if (sel) {
      Array.from(sel.options).forEach(opt => {
        if (opt.value) chats.push({ id: opt.value, title: opt.textContent.trim() });
      });
    }
    const listEl = box.querySelector('#tsb-fwd-list');
    const okBtn = box.querySelector('#tsb-dlg-ok');
    const searchEl = box.querySelector('#tsb-fwd-search');

    function renderChats() {
      const q = (searchEl.value || '').trim().toLowerCase();
      const filtered = chats.filter(c => !q || c.title.toLowerCase().includes(q) || String(c.id).includes(q));
      if (!filtered.length) {
        listEl.innerHTML = '<div style="color:#8ea6cb;padding:12px;text-align:center;">No matching chats.</div>';
        return;
      }
      listEl.innerHTML = '';
      filtered.forEach(c => {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'tsb-fwd-row' + (String(targetChatId) === String(c.id) ? ' selected' : '');
        btn.innerHTML = `<span>${escHtml(c.title)}</span><span style="font-size:11px;color:#8ea6cb;">${escHtml(String(c.id))}</span>`;
        btn.addEventListener('click', () => {
          targetChatId = Number(c.id);
          okBtn.disabled = false;
          renderChats();
        });
        listEl.appendChild(btn);
      });
    }
    searchEl.addEventListener('input', renderChats);
    renderChats();

    okBtn.addEventListener('click', async () => {
      if (!targetChatId) return;
      const sendCopy = !!box.querySelector('#tsb-fwd-copy')?.checked;
      const fromChat = Number(list[0].chat_id);
      const mids = list.map(x => Number(x.message_id));
      closeTgDialog();
      try {
        const r = await _origFetch('/api/channel-browser/forward', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ from_chat_id: fromChat, to_chat_id: targetChatId, message_ids: mids, send_copy: sendCopy })
        });
        if (r.ok) {
          showTgToast(mids.length === 1 ? 'Message forwarded' : `${mids.length} messages forwarded`);
        } else {
          const d = await r.json().catch(() => ({}));
          showTgToast('Forward failed: ' + (d.error || 'error'));
        }
      } catch (_) {
        showTgToast('Forward request failed');
      }
    });
  }

  // 1:1 Port of tdesktop history_view_compose_controls.cpp -> Reply & Edit Preview Bar above Main Composer
  let __tsbMainComposeMode = { mode: 'none', item: null };

  function ensureMainComposeContextBar() {
    const inp = document.getElementById('channel-compose-input') || (document.getElementById('channel-compose-input') || document.querySelector('#view-channel-browser textarea[placeholder*="message"], #channel-msg-input, textarea[placeholder*="Write a message"]'));
    if (!inp) return null;
    let bar = document.getElementById('tsb-main-compose-bar');
    if (!bar) {
      bar = document.createElement('div');
      bar.id = 'tsb-main-compose-bar';
      bar.className = 'tsb-compose-ctx-bar';
      bar.innerHTML = `
        <div class="tsb-compose-ctx-meta">
          <div class="tsb-compose-ctx-title" id="tsb-mcb-title"></div>
          <div class="tsb-compose-ctx-prev" id="tsb-mcb-prev"></div>
        </div>
        <button type="button" class="tsb-compose-ctx-close" id="tsb-mcb-close" title="Cancel">✕</button>
      `;
      const row = inp.closest('.composer-row, .channel-composer, form') || inp.parentElement;
      if (row && row.parentElement) {
        row.parentElement.insertBefore(bar, row);
      } else if (inp.parentElement) {
        inp.parentElement.insertBefore(bar, inp);
      }
      bar.querySelector('#tsb-mcb-close').addEventListener('click', clearMainComposeMode);

      const sendBtn = row ? row.querySelector('button[type="submit"], button.btn-primary, button') : null;
      const interceptSubmit = async (ev) => {
        if (__tsbMainComposeMode.mode === 'none' || !__tsbMainComposeMode.item) return false;
        ev.preventDefault();
        ev.stopImmediatePropagation();
        const ft = (typeof window.__tsbSerializeComposer === 'function') ? window.__tsbSerializeComposer(inp) : { text: (inp.value || ''), entities: [] };
        const txt = (ft.text || '').trim();
        const ents = ft.entities || [];
        if (!txt) return true;
        const target = __tsbMainComposeMode.item;
        const mode = __tsbMainComposeMode.mode;
        inp.value = '';
        if (mode === 'reply' && typeof window.__tsbScheduleDraftSync === 'function') window.__tsbScheduleDraftSync(true, 0, '', []);
        clearMainComposeMode(true);
        if (mode === 'edit') {
          const r = await _origFetch('/api/channel-browser/edit', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ chat_id: target.chat_id, message_id: target.message_id, text: txt, entities: ents })
          });
          if (r.ok) {
            target.text = txt;
            target.entities = ents;
            target.edit_date = Math.floor(Date.now() / 1000);
            applyLiveFilterSortAndRender(true);
            showTgToast('Message edited');
          } else {
            showTgToast('Edit failed');
          }
        } else if (mode === 'reply') {
          const r = await _origFetch('/api/channel-browser/reply', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ chat_id: target.chat_id, reply_to: target.message_id, message_id: target.message_id, text: txt, entities: ents })
          });
          if (r.ok) {
            showTgToast('Reply sent');
            triggerSilentFeedRefresh();
          } else {
            showTgToast('Reply failed');
          }
        }
        return true;
      };
      if (sendBtn && !sendBtn.dataset.tsbCtxBound) {
        sendBtn.dataset.tsbCtxBound = '1';
        sendBtn.addEventListener('click', interceptSubmit, true);
      }
      if (!inp.dataset.tsbCtxKeyBound) {
        inp.dataset.tsbCtxKeyBound = '1';
        inp.addEventListener('keydown', (e) => {
          if (e.key === 'Enter' && !e.shiftKey && __tsbMainComposeMode.mode !== 'none') {
            interceptSubmit(e);
          } else if (e.key === 'Escape' && __tsbMainComposeMode.mode !== 'none') {
            clearMainComposeMode();
          }
        }, true);
      }
    }
    return { bar, inp };
  }

  function activateMainComposeMode(mode, it) {
    const res = ensureMainComposeContextBar();
    if (!res) return;
    const { bar, inp } = res;
    __tsbMainComposeMode = { mode, item: it };
    const titleEl = bar.querySelector('#tsb-mcb-title');
    const prevEl = bar.querySelector('#tsb-mcb-prev');
    bar.classList.remove('mode-edit');
    if (mode === 'edit') {
      bar.classList.add('mode-edit');
      titleEl.textContent = `Edit Message #${it.message_id}`;
      prevEl.textContent = it.text || it.caption || it.file_name || '';
      if (typeof window.__tsbRenderFormattedToEditor === 'function') {
        window.__tsbRenderFormattedToEditor(inp, it.text || it.caption || '', it.entities || []);
      } else {
        inp.value = it.text || it.caption || '';
      }
    } else {
      titleEl.textContent = `Reply to ${it.sender_name || getActiveChannelTitle() || ('#' + it.message_id)} (#${it.message_id})`;
      prevEl.textContent = it.text || it.caption || it.file_name || '(Media message)';
      if (typeof window.__tsbScheduleDraftSync === 'function') window.__tsbScheduleDraftSync(true);
    }
    bar.classList.add('open');
    inp.focus();
  }

  function clearMainComposeMode(skipDraftSync) {
    const wasReply = __tsbMainComposeMode.mode === 'reply';
    const wasEdit = __tsbMainComposeMode.mode === 'edit';
    __tsbMainComposeMode = { mode: 'none', item: null };
    const bar = document.getElementById('tsb-main-compose-bar');
    if (bar) bar.classList.remove('open', 'mode-edit');
    // Issue #26: Clear residual edited caption from #channel-compose-input whenever exiting Edit Mode
    if (wasEdit) {
      const inp = document.getElementById('channel-compose-input');
      if (inp) {
        if ('value' in inp) inp.value = '';
        if (inp.isContentEditable) {
          inp.innerHTML = '';
          inp.textContent = '';
        }
        try { inp.dispatchEvent(new Event('input', { bubbles: true })); } catch (_) {}
      }
    }
    if (wasReply && !skipDraftSync && typeof window.__tsbScheduleDraftSync === 'function') {
      window.__tsbScheduleDraftSync(true);
    }
  }

  // =========================================================================
  // 16B. v4.15.0 In-Pane Comments View (1:1 Telegram Section Navigation + Back
  //      Button + Identical TSB Top/Bottom Split Upload Dropzone, ZERO Modal)
  // =========================================================================
  let __tsbActiveCommentItem = null;
  let __tsbSavedMainScrollTop = 0;
  let __tsbHiddenMainNodes = [];
  let __tsbCommentThreadInfo = { thread_chat_id: 0, thread_root_id: 0, reply_to_id: 0, reply_to_label: '', edit_id: 0 };

  function updateInPaneCommentComposeBar() {
    const bar = document.getElementById('tsb-inpane-ctx-bar');
    const titleEl = document.getElementById('tsb-inpane-ctx-title');
    const prevEl = document.getElementById('tsb-inpane-ctx-prev');
    if (!bar || !titleEl || !prevEl) return;
    bar.classList.remove('mode-edit');
    if (__tsbCommentThreadInfo.edit_id > 0) {
      bar.classList.add('open', 'mode-edit');
      titleEl.textContent = `Edit Comment #${__tsbCommentThreadInfo.edit_id}`;
      prevEl.textContent = __tsbCommentThreadInfo.reply_to_label || '';
    } else if (__tsbCommentThreadInfo.reply_to_id > 0) {
      bar.classList.add('open');
      titleEl.textContent = `Reply to #${__tsbCommentThreadInfo.reply_to_id}`;
      prevEl.textContent = __tsbCommentThreadInfo.reply_to_label || '';
    } else {
      bar.classList.remove('open');
    }
  }

  async function uploadFilesToCommentThread(fileList, forcedMode) {
    if (!fileList || !fileList.length || !__tsbActiveCommentItem) return;
    const targetChat = __tsbCommentThreadInfo.thread_chat_id || __tsbActiveCommentItem.chat_id;
    const replyId = __tsbCommentThreadInfo.reply_to_id || __tsbCommentThreadInfo.thread_root_id || __tsbActiveCommentItem.message_id;
    const sendMode = forcedMode === 'media' ? 'media' : 'document';
    const inp = document.getElementById('tsb-inpane-input');
    const cap = inp ? inp.value.trim() : '';
    if (inp) inp.value = '';
    for (const file of Array.from(fileList)) {
      const fd = new FormData();
      fd.append('chat_id', String(targetChat));
      fd.append('reply_to_message_id', String(replyId));
      fd.append('send_mode', sendMode);
      fd.append('caption', cap);
      fd.append('file', file, file.name);
      try {
        await _origFetch('/api/channel-browser/upload', { method: 'POST', body: fd });
      } catch (_) {}
    }
    showTgToast(`Queued ${fileList.length} file(s) as ${sendMode === 'media' ? 'Media' : 'Document'}`);
    __tsbCommentThreadInfo.reply_to_id = 0;
    __tsbCommentThreadInfo.reply_to_label = '';
    updateInPaneCommentComposeBar();
    if (typeof pollUploadQueue === 'function') pollUploadQueue();
    setTimeout(() => { if (__tsbActiveCommentItem) loadTelegramComments(__tsbActiveCommentItem); }, 1000);
  }

  function getScopedFeedStage() {
    const feed = document.getElementById('channel-items');
    if (!feed) return document.getElementById('view-channel-browser') || document.body;
    const stage = feed.parentElement || feed;
    stage.classList.add('tsb-slide-stage');
    feed.classList.add('tsb-feed-under');
    return stage;
  }

  function closeTelegramCommentsView() {
    const pane = document.getElementById('tsb-comments-inpane');
    if (pane) {
      pane.classList.remove('open', 'drag-active');
    }
    const feed = document.getElementById('channel-items');
    if (feed) {
      feed.classList.remove('slid-out');
      feed.scrollTop = __tsbSavedMainScrollTop;
    }
    __tsbActiveCommentItem = null;
    __tsbCommentThreadInfo = { thread_chat_id: 0, thread_root_id: 0, reply_to_id: 0, reply_to_label: '', edit_id: 0 };
    updateInPaneCommentComposeBar();
  }

  function ensureInPaneCommentsView() {
    let pane = document.getElementById('tsb-comments-inpane');
    if (pane) return pane;
    const host = getScopedFeedStage();
    pane = document.createElement('div');
    pane.id = 'tsb-comments-inpane';
    pane.innerHTML = `
      <div class="tsb-split-drop-ov" id="tsb-inpane-drop-ov">
        <div class="tsb-split-zone zone-media" data-drop-mode="media">
          <div>🎬 Drop here to Send as Media</div>
          <div class="tsb-split-zone-sub">Streamable video / compressed photo / audio into this thread</div>
        </div>
        <div class="tsb-split-zone zone-doc" data-drop-mode="document">
          <div>📄 Drop here to Send as Document</div>
          <div class="tsb-split-zone-sub">Original uncompressed file · Uses Uploads Only adapter &amp; FIFO queue</div>
        </div>
      </div>
      <div class="tsb-inpane-hdr">
        <div class="tsb-inpane-hdr-left">
          <button type="button" class="tsb-inpane-back" id="tsb-inpane-back-btn" title="Back to Items List (Esc)">
            <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2.3" stroke-linecap="round" stroke-linejoin="round"><line x1="19" y1="12" x2="5" y2="12"/><polyline points="12 19 5 12 12 5"/></svg>
          </button>
          <div>
            <div class="tsb-inpane-title" id="tsb-inpane-title">Comments</div>
            <div class="tsb-inpane-sub" id="tsb-inpane-count">Loading comments...</div>
          </div>
        </div>
        <button type="button" class="tsb-btn-sec" id="tsb-inpane-refresh">Refresh</button>
      </div>
      <div class="tsb-inpane-post" id="tsb-inpane-post"></div>
      <div class="tsb-inpane-feed" id="tsb-inpane-list"><div class="tsb-tgc-empty">Loading discussion thread...</div></div>
      <div style="padding:0 16px;background:#0d1b33;">
        <div class="tsb-compose-ctx-bar" id="tsb-inpane-ctx-bar">
          <div class="tsb-compose-ctx-meta">
            <div class="tsb-compose-ctx-title" id="tsb-inpane-ctx-title"></div>
            <div class="tsb-compose-ctx-prev" id="tsb-inpane-ctx-prev"></div>
          </div>
          <button type="button" class="tsb-compose-ctx-close" id="tsb-inpane-ctx-clear" title="Cancel">✕</button>
        </div>
      </div>
      <div class="tsb-inpane-hint">Drag files into top/bottom zone to choose send mode before upload</div>
      <div class="tsb-inpane-composer">
        <input type="file" id="tsb-inpane-file-pick" multiple style="display:none;">
        <button type="button" class="tsb-attach-btn" id="tsb-inpane-attach-btn" title="Attach media or files (supports Reply with Media)">
          <svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21.44 11.05l-9.19 9.19a6 6 0 0 1-8.49-8.49l9.19-9.19a4 4 0 0 1 5.66 5.66l-9.2 9.19a2 2 0 0 1-2.83-2.83l8.49-8.48"/></svg>
        </button>
        <textarea class="tsb-inpane-textarea" id="tsb-inpane-input" rows="1" placeholder="Write a message..."></textarea>
        <button type="button" class="tsb-btn-primary" id="tsb-inpane-send" style="height:40px;padding:0 20px;">Send</button>
      </div>
    `;
    host.appendChild(pane);

    pane.querySelector('#tsb-inpane-back-btn').addEventListener('click', closeTelegramCommentsView);
    pane.querySelector('#tsb-inpane-refresh').addEventListener('click', () => {
      if (__tsbActiveCommentItem) loadTelegramComments(__tsbActiveCommentItem);
    });
    pane.querySelector('#tsb-inpane-ctx-clear').addEventListener('click', () => {
      __tsbCommentThreadInfo.reply_to_id = 0;
      __tsbCommentThreadInfo.edit_id = 0;
      __tsbCommentThreadInfo.reply_to_label = '';
      updateInPaneCommentComposeBar();
    });

    // Rock-solid leak-proof drag & drop handling (NEVER gets stuck!)
    const clearDrag = () => {
      pane.classList.remove('drag-active');
      pane.querySelectorAll('.tsb-split-zone').forEach(z => z.classList.remove('zone-hover'));
    };
    pane.addEventListener('dragenter', (e) => {
      if (!e.dataTransfer || !Array.from(e.dataTransfer.types || []).includes('Files')) return;
      if (window.__tsbIsBlockingModalOpen && window.__tsbIsBlockingModalOpen()) {
        pane.classList.remove('drag-active');
        return;
      }
      e.preventDefault();
      pane.classList.add('drag-active');
    });
    pane.addEventListener('dragover', (e) => {
      if (window.__tsbIsBlockingModalOpen && window.__tsbIsBlockingModalOpen()) {
        pane.classList.remove('drag-active');
        return;
      }
      if (!pane.classList.contains('drag-active')) return;
      e.preventDefault();
      const rect = pane.getBoundingClientRect();
      const isTop = (e.clientY - rect.top) < (rect.height / 2);
      const zm = pane.querySelector('.zone-media');
      const zd = pane.querySelector('.zone-doc');
      if (zm) zm.classList.toggle('zone-hover', isTop);
      if (zd) zd.classList.toggle('zone-hover', !isTop);
    });
    pane.addEventListener('dragleave', (e) => {
      const rect = pane.getBoundingClientRect();
      if (e.clientX <= rect.left || e.clientX >= rect.right || e.clientY <= rect.top || e.clientY >= rect.bottom) {
        clearDrag();
      }
    });
    pane.addEventListener('drop', (e) => {
      e.preventDefault();
      const rect = pane.getBoundingClientRect();
      const isTop = (e.clientY - rect.top) < (rect.height / 2);
      const files = e.dataTransfer ? e.dataTransfer.files : null;
      clearDrag();
      if (files && files.length) {
        openSendFilesBox(Array.from(files), {
          context: 'comment',
          defaultMode: isTop ? 'media' : 'document'
        });
      }
    });
    window.addEventListener('dragend', clearDrag);
    window.addEventListener('blur', clearDrag);
    document.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        clearDrag();
        if (__tsbActiveCommentItem && !document.getElementById('tsb-tg-dialog-bg')?.classList.contains('open')) {
          closeTelegramCommentsView();
        }
      }
    });

    const sendFn = async () => {
      const inp = document.getElementById('tsb-inpane-input');
      const txt = inp ? inp.value.trim() : '';
      if (!txt || !__tsbActiveCommentItem) return;
      inp.value = '';
      if (__tsbCommentThreadInfo.edit_id > 0) {
        const editId = __tsbCommentThreadInfo.edit_id;
        __tsbCommentThreadInfo.edit_id = 0;
        __tsbCommentThreadInfo.reply_to_label = '';
        updateInPaneCommentComposeBar();
        try {
          await _origFetch('/api/channel-browser/edit', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
              chat_id: __tsbCommentThreadInfo.thread_chat_id || __tsbActiveCommentItem.chat_id,
              message_id: editId,
              text: txt
            })
          });
          showTgToast('Comment edited');
          await loadTelegramComments(__tsbActiveCommentItem);
        } catch (_) {}
        return;
      }
      try {
        await _origFetch('/api/channel-browser/comment', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            chat_id: __tsbActiveCommentItem.chat_id,
            message_id: __tsbCommentThreadInfo.reply_to_id || __tsbActiveCommentItem.message_id,
            text: txt
          })
        });
        __tsbCommentThreadInfo.reply_to_id = 0;
        __tsbCommentThreadInfo.reply_to_label = '';
        updateInPaneCommentComposeBar();
        showTgToast('Comment sent');
        await loadTelegramComments(__tsbActiveCommentItem);
      } catch (_) {}
    };
    const cPick = pane.querySelector('#tsb-inpane-file-pick');
    pane.querySelector('#tsb-inpane-attach-btn')?.addEventListener('click', () => cPick && cPick.click());
    cPick?.addEventListener('change', () => {
      if (cPick.files && cPick.files.length) {
        openSendFilesBox(Array.from(cPick.files), { context: 'comment', defaultMode: 'document' });
      }
      cPick.value = '';
    });
    pane.querySelector('#tsb-inpane-send').addEventListener('click', sendFn);
    pane.querySelector('#tsb-inpane-input').addEventListener('keydown', (e) => {
      if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); sendFn(); }
    });
    return pane;
  }

  async function loadTelegramComments(it) {
    const list = document.getElementById('tsb-inpane-list');
    const cntEl = document.getElementById('tsb-inpane-count');
    if (!list) return;
    try {
      const r = await _origFetch(`/api/channel-browser/comments?chat_id=${encodeURIComponent(it.chat_id)}&message_id=${encodeURIComponent(it.message_id)}`);
      const d = await r.json();
      if (d && d.thread_chat_id) __tsbCommentThreadInfo.thread_chat_id = d.thread_chat_id;
      if (d && d.thread_root_id) __tsbCommentThreadInfo.thread_root_id = d.thread_root_id;
      const arr = (d && Array.isArray(d.comments)) ? d.comments : [];
      if (cntEl) cntEl.textContent = `${arr.length} comment${arr.length === 1 ? '' : 's'}`;
      if (!arr.length) {
        list.innerHTML = '<div class="tsb-tgc-empty">No comments yet. Write a message below or drag &amp; drop files into the top/bottom zone to upload.</div>';
        return;
      }
      const prevScroll = list.scrollTop;
      const wasNearBottom = (list.scrollHeight - list.scrollTop - list.clientHeight) < 80;
      list.innerHTML = '';
      for (const c of arr) {
        const card = document.createElement('div');
        card.className = 'tsb-tgc-card';
        const tStr = c.date ? new Date(c.date * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', hour12: false }) : '';
        const ext = c.file_name && c.file_name.includes('.') ? c.file_name.split('.').pop().toUpperCase() : (c.media_kind && c.media_kind !== 'text' ? c.media_kind.toUpperCase() : '');
        const thumbHtml = c.has_media ? `
          <div class="tsb-tgc-thumb" title="Play / Open media">
            <img src="${escHtml(c.thumbnail_url || '')}" alt="" onerror="this.style.display='none';">
            <button type="button" class="tsb-tgc-play" title="Play / Open">
              <svg viewBox="0 0 24 24" width="13" height="13" fill="currentColor"><polygon points="6,4 20,12 6,20"/></svg>
            </button>
          </div>` : '';
        const mediaBtns = c.has_media
          ? `<button type="button" class="tsb-tgc-act" data-act="open">Open</button><button type="button" class="tsb-tgc-act primary" data-act="download">Download</button>`
          : '';
        card.innerHTML = `
          ${thumbHtml}
          <div class="tsb-tgc-body">
            <div class="tsb-tgc-top">
              <div class="tsb-tgc-meta-row">
                <span class="tsb-tgc-b-author">${escHtml(c.sender_name || 'Member')}</span>
                <span class="tsb-tgc-pill">#${c.message_id}</span>
                ${c.size > 0 ? `<span class="tsb-tgc-pill">${fmtBytes(c.size)}</span>` : ''}
                ${ext ? `<span class="tsb-tgc-pill">${escHtml(ext)}</span>` : ''}
              </div>
              <div class="tsb-tgc-actions">
                ${mediaBtns}
                <button type="button" class="tsb-tgc-act" data-act="reply">Reply</button>
                <button type="button" class="tsb-tgc-act" data-act="edit">Edit</button>
                <button type="button" class="tsb-tgc-act danger" data-act="delete">Delete</button>
              </div>
            </div>
            <div class="tsb-tgc-b-text">${formatTelegramText(c.text || c.caption || c.file_name || '(Media)', c.entities)}</div>
            <div class="tsb-tgc-b-time">${escHtml(tStr)}</div>
          </div>
        `;
        const openMedia = () => { if (c.stream_url) openInAppMediaPlayer(c); };
        const thumbEl = card.querySelector('.tsb-tgc-thumb');
        if (thumbEl) thumbEl.addEventListener('click', openMedia);
        const openBtn = card.querySelector('[data-act="open"]');
        if (openBtn) openBtn.addEventListener('click', openMedia);
        const dlBtn = card.querySelector('[data-act="download"]');
        if (dlBtn) dlBtn.addEventListener('click', () => {
          if (!c.download_url) return;
          const a = document.createElement('a'); a.href = c.download_url; a.download = c.file_name || ('file_' + c.message_id);
          document.body.appendChild(a); a.click(); a.remove();
        });
        card.querySelector('[data-act="reply"]').addEventListener('click', () => {
          __tsbCommentThreadInfo.edit_id = 0;
          __tsbCommentThreadInfo.reply_to_id = c.message_id;
          __tsbCommentThreadInfo.reply_to_label = (c.text || c.file_name || '').slice(0, 64);
          updateInPaneCommentComposeBar();
          const inp = document.getElementById('tsb-inpane-input'); if (inp) inp.focus();
        });
        card.querySelector('[data-act="edit"]').addEventListener('click', () => {
          __tsbCommentThreadInfo.reply_to_id = 0;
          __tsbCommentThreadInfo.edit_id = c.message_id;
          __tsbCommentThreadInfo.reply_to_label = (c.text || c.caption || '').slice(0, 64);
          updateInPaneCommentComposeBar();
          const inp = document.getElementById('tsb-inpane-input');
          if (inp) { inp.value = c.text || c.caption || ''; inp.focus(); }
        });
        card.querySelector('[data-act="delete"]').addEventListener('click', () => {
          const itemObj = Object.assign({}, c, { chat_id: c.chat_id || __tsbCommentThreadInfo.thread_chat_id || it.chat_id });
          openDeleteMessagesBox([itemObj], () => loadTelegramComments(it));
        });
        card.addEventListener('contextmenu', (e) => {
          e.preventDefault(); e.stopPropagation();
          const itemObj = Object.assign({}, c, { chat_id: c.chat_id || __tsbCommentThreadInfo.thread_chat_id || it.chat_id });
          openTelegramContextMenu(e, itemObj);
        });
        list.appendChild(card);
      }
      list.scrollTop = wasNearBottom ? list.scrollHeight : prevScroll;
    } catch (_) {
      if (cntEl) cntEl.textContent = '0 comments';
      list.innerHTML = '<div class="tsb-tgc-empty">No linked discussion comments found for this post.</div>';
    }
  }

  function openTelegramCommentsView(it) {
    const pane = ensureInPaneCommentsView();
    const host = pane.parentElement;
    const feed = document.getElementById('channel-items');
    __tsbSavedMainScrollTop = feed ? feed.scrollTop : 0;

    // 1:1 tdesktop SlideAnimation: slide underlying feed slightly left while Comments slides in FromRight inside the feed column ONLY!
    if (feed) feed.classList.add('slid-out');

    __tsbActiveCommentItem = it;
    __tsbCommentThreadInfo = { thread_chat_id: it.chat_id || 0, thread_root_id: it.message_id || 0, reply_to_id: 0, reply_to_label: '', edit_id: 0 };
    updateInPaneCommentComposeBar();
    const chName = getActiveChannelTitle() || 'Channel';
    const titleEl = document.getElementById('tsb-inpane-title');
    if (titleEl) titleEl.textContent = `Comments · ${chName}`;
    const postEl = document.getElementById('tsb-inpane-post');
    if (postEl) {
      postEl.innerHTML = `
        <div class="tsb-tgc-post-sender">${escHtml(it.sender_name || chName)} · #${it.message_id}</div>
        <div class="tsb-tgc-post-body">${formatTelegramText(it.caption || it.text || it.file_name || '(Media post)', it.entities)}</div>
      `;
    }
    const list = document.getElementById('tsb-inpane-list');
    if (list) list.innerHTML = '<div class="tsb-tgc-empty">Loading comments...</div>';
    requestAnimationFrame(() => pane.classList.add('open'));
    loadTelegramComments(it);
    setTimeout(() => { const inp = document.getElementById('tsb-inpane-input'); if (inp) inp.focus(); }, 60);
  }

  // =========================================================================
  // 17. Click Outside Item List Immediately Terminates Selection
  // =========================================================================
  function clearAllItemSelection() {
    if (!selState.orderedIds.length && !document.querySelector('.tg-msg-row.selected')) return;
    selState.orderedIds = [];
    selState.anchorId = null;
    selState.focusId = null;
    document.querySelectorAll('.tg-msg-row.selected, .tg-msg-row.focused').forEach(el => {
      el.classList.remove('selected', 'focused', 'multi');
    });
    if (typeof syncSelectionUI === 'function') syncSelectionUI();
    const props = document.getElementById('channel-props-panel') || document.querySelector('.channel-props-panel');
    if (props && props.querySelector('.props-body')) {
      props.querySelector('.props-body').innerHTML = '<div style="color:#7f91a4;font-size:13px;">Select a message to view its properties.</div>';
    }
  }

  // Issue #36: Non-destructive Windows Explorer selection semantics!
  // Clicking outside #channel-items (header, search, sidebar, pinned bar, toolbar) NEVER wipes selection.
  // Only an unmodified left-click on empty whitespace INSIDE #channel-items (or pressing Escape) clears selection.
  document.addEventListener('click', (e) => {
    if (e.button !== 0 || e.ctrlKey || e.metaKey || e.shiftKey || window.__tsbMultiDragMode) return;
    const feed = document.getElementById('channel-items');
    if (!feed || !feed.contains(e.target)) return;
    if (feed.dataset.tsbSuppressClick) return;
    if (e.target.closest('.tg-msg-row[data-message-id], button, a, input, textarea, select')) return;
    clearAllItemSelection();
  });

  // Issue #36: Full Windows Explorer Keyboard Selection (ArrowUp/Down, Shift+Arrow, Ctrl+Arrow, Ctrl+Space, Home/End, Escape)
  document.addEventListener('keydown', (e) => {
    const tag = (e.target && e.target.tagName || '').toLowerCase();
    if (tag === 'input' || tag === 'textarea' || tag === 'select' || (e.target && e.target.isContentEditable)) return;
    if (document.querySelector('.tsb-modal-bg.open, #tsb-upload-popup-bg.open, #tsb-live-modal-bg.open, #tsb-player-modal-bg.open, #tsb-tg-dialog-bg.open')) return;
    const feed = document.getElementById('channel-items');
    if (!feed || feed.offsetParent === null) return;
    const vis = getVisibleMessageIds();
    if (!vis.length) return;

    if (e.key === 'Escape') {
      if (selState.orderedIds.length) {
        e.preventDefault();
        clearAllItemSelection();
      }
      return;
    }
    if (e.key === ' ' && (e.ctrlKey || e.metaKey)) {
      const fid = selState.focusId || selState.anchorId || vis[0];
      if (fid) {
        e.preventDefault();
        const idx = selState.orderedIds.indexOf(fid);
        if (idx >= 0) selState.orderedIds.splice(idx, 1);
        else selState.orderedIds.push(fid);
        selState.focusId = fid;
        if (!selState.anchorId) selState.anchorId = fid;
        syncSelectionUI();
      }
      return;
    }
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp' || e.key === 'Home' || e.key === 'End') {
      e.preventDefault();
      let curIdx = selState.focusId ? vis.indexOf(selState.focusId) : (selState.orderedIds.length ? vis.indexOf(selState.orderedIds[selState.orderedIds.length - 1]) : -1);
      let nextIdx = curIdx;
      if (e.key === 'ArrowDown') nextIdx = curIdx < 0 ? 0 : Math.min(vis.length - 1, curIdx + 1);
      else if (e.key === 'ArrowUp') nextIdx = curIdx < 0 ? vis.length - 1 : Math.max(0, curIdx - 1);
      else if (e.key === 'Home') nextIdx = 0;
      else if (e.key === 'End') nextIdx = vis.length - 1;
      const nextId = vis[nextIdx];
      if (!nextId) return;
      if (e.ctrlKey && !e.shiftKey) {
        // Windows Explorer Ctrl+Arrow: move focus ring ONLY without altering selection!
        selState.focusId = nextId;
        syncSelectionUI();
      } else {
        applyExplorerClick(nextId, { shiftKey: e.shiftKey, ctrlKey: e.ctrlKey || e.metaKey });
      }
      const rowEl = feed.querySelector(`.tg-msg-row[data-message-id="${nextId}"]`);
      if (rowEl && rowEl.scrollIntoView) rowEl.scrollIntoView({ block: 'nearest' });
    }
  });

  // =========================================================================
  // 18. v4.15.0 Authentic 1:1 Telegram Desktop Right-Click Context Menu +
  //     Real-Time WebSocket Hot-Reload Sync
  // =========================================================================
  function ensureTelegramContextMenu() {
    if (document.getElementById('tsb-tg-ctx-wrap')) return;
    const wrap = document.createElement('div');
    wrap.id = 'tsb-tg-ctx-wrap';
    wrap.innerHTML = `<div class="tsb-ctx-react-bar" id="tsb-ctx-react-bar"></div><div class="tsb-ctx-menu" id="tsb-ctx-menu"></div>`;
    document.body.appendChild(wrap);
    document.addEventListener('click', () => wrap.classList.remove('open'));
    document.addEventListener('keydown', (e) => { if (e.key === 'Escape') wrap.classList.remove('open'); });
    window.addEventListener('scroll', () => wrap.classList.remove('open'), true);
  }

  function fmtTgSentFooter(unixSec, editDate) {
    if (!unixSec) return '';
    const d = new Date(unixSec * 1000);
    const m = d.getMonth() + 1, day = d.getDate(), y = d.getFullYear();
    const hh = String(d.getHours()).padStart(2, '0');
    const mm = String(d.getMinutes()).padStart(2, '0');
    return `sent on ${m}/${day}/${y} at ${hh}:${mm}${editDate ? ' (edited)' : ''}`;
  }

  const TG_ICONS = {
    play: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round"><polygon points="6 4 20 12 6 20 6 4"/></svg>',
    reply: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="9 14 4 9 9 4"/><path d="M20 20v-7a4 4 0 0 0-4-4H4"/></svg>',
    comment: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21 11.5a8.38 8.38 0 0 1-.9 3.8 8.5 8.5 0 0 1-7.6 4.7 8.38 8.38 0 0 1-3.8-.9L3 21l1.9-5.7a8.38 8.38 0 0 1-.9-3.8 8.5 8.5 0 0 1 4.7-7.6 8.38 8.38 0 0 1 3.8-.9h.5a8.48 8.48 0 0 1 8 8v.5z"/></svg>',
    edit: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 20h9"/><path d="M16.5 3.5a2.121 2.121 0 0 1 3 3L7 19l-4 1 1-4L16.5 3.5z"/></svg>',
    pin: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 17v5"/><path d="M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z"/></svg>',
    save: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="7 10 12 15 17 10"/><line x1="12" y1="15" x2="12" y2="3"/></svg>',
    link: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M10 13a5 5 0 0 0 7.54.54l3-3a5 5 0 0 0-7.07-7.07l-1.72 1.71"/><path d="M14 11a5 5 0 0 0-7.54-.54l-3 3a5 5 0 0 0 7.07 7.07l1.71-1.71"/></svg>',
    copy: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="9" y="9" width="13" height="13" rx="2" ry="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/></svg>',
    forward: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="15 14 20 9 15 4"/><path d="M4 20v-7a4 4 0 0 1 4-4h12"/></svg>',
    del: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="3 6 5 6 21 6"/><path d="M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"/><path d="M10 11v6"/><path d="M14 11v6"/></svg>',
    select: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><polyline points="9 12 11 14 15 10"/></svg>'
  };

  function openTelegramContextMenu(e, it) {
    e.preventDefault();
    e.stopPropagation();
    ensureTelegramContextMenu();
    const wrap = document.getElementById('tsb-tg-ctx-wrap');
    const rbar = document.getElementById('tsb-ctx-react-bar');
    const menu = document.getElementById('tsb-ctx-menu');
    if (!wrap || !rbar || !menu) return;

    const multi = selState.orderedIds.length > 1 && selState.orderedIds.includes(Number(it.message_id));
    rbar.style.display = multi ? 'none' : 'inline-flex';
    rbar.innerHTML = '';
    if (!multi) {
      ['❤️', '👍', '👎', '🔥', '🥰', '👏'].forEach(em => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'tsb-ctx-react-btn';
        b.textContent = em;
        b.title = 'React ' + em;
        b.addEventListener('click', async (ev) => {
          ev.stopPropagation();
          wrap.classList.remove('open');
          try {
            const r = await _origFetch('/api/channel-browser/react', {
              method: 'POST', headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify({ chat_id: it.chat_id, message_id: it.message_id, emoji: em })
            });
            showTgToast(r.ok ? `Reaction ${em} sent` : 'Reaction failed');
          } catch (_) {}
        });
        rbar.appendChild(b);
      });
    }

    const items = [];
    if (multi) {
      const selectedObjs = selState.orderedIds.map(id => tgItemCache.get(Number(id))).filter(Boolean);
      const n = selectedObjs.length;
      items.push({ icon: TG_ICONS.play, label: `Create Livestream Playlist (${n})`, fn: () => { const b = document.getElementById('channel-btn-livestream'); if (b) b.click(); } });
      items.push({ icon: TG_ICONS.forward, label: `Forward Selected (${n})`, fn: () => openForwardShareBox(selectedObjs) });
      items.push({ icon: TG_ICONS.link, label: `Copy Stream Links (${n})`, fn: () => {
        const urls = selState.orderedIds.map(id => {
          const x = tgItemCache.get(Number(id));
          return x && x.stream_url ? (window.location.origin + x.stream_url) : `https://t.me/c/${it.chat_id}/${id}`;
        }).join('\n');
        navigator.clipboard.writeText(urls).then(() => showTgToast(`Copied ${n} stream links`)).catch(() => {});
      }});
      items.push({ icon: TG_ICONS.del, label: `Delete Selected (${n})`, danger: true, fn: () => openDeleteMessagesBox(selectedObjs) });
      items.push({ icon: TG_ICONS.select, label: 'Clear Selection', fn: () => clearAllItemSelection() });
    } else {
      const hasMedia = !!it.has_media;
      const isStreamable = hasMedia && /video|audio|image/i.test(String(it.media_kind || it.mime_type || ''));
      if (isStreamable) {
        items.push({ icon: TG_ICONS.play, label: 'Open / Play', fn: () => handleCardAction('open', it) });
      }
      items.push({ icon: TG_ICONS.reply, label: 'Reply', fn: () => handleCardAction('reply', it) });
      if (!__tsbActiveCommentItem) {
        items.push({ icon: TG_ICONS.comment, label: 'Comments', fn: () => openTelegramCommentsView(it) });
      }
      if (it.text || it.caption) {
        items.push({ icon: TG_ICONS.copy, label: 'Copy Text', fn: () => {
          // Issue #10: Strip extraneous leading/trailing newlines from copied message caption/text
          const rawPlain = String(it.text || it.caption || '');
          const plain = rawPlain.replace(/^(?:\r?\n)+|(?:\r?\n)+$/g, '');
          const ents = (it.entities && it.entities.length) ? it.entities : ((it.caption_entities && it.caption_entities.length) ? it.caption_entities : []);
          let html = (typeof formatTelegramText === 'function' && ents.length) ? formatTelegramText(plain, ents) : '';
          if (html) html = html.replace(/^(?:\s|<br\s*\/?>|\r|\n)+|(?:\s|<br\s*\/?>|\r|\n)+$/gi, '');
          if (html && navigator.clipboard && typeof navigator.clipboard.write === 'function' && typeof ClipboardItem === 'function') {
            const item = new ClipboardItem({
              'text/html': new Blob([html], { type: 'text/html' }),
              'text/plain': new Blob([plain], { type: 'text/plain' })
            });
            navigator.clipboard.write([item]).then(() => showTgToast('Rich text copied to clipboard')).catch(() => {
              navigator.clipboard.writeText(plain).then(() => showTgToast('Text copied to clipboard')).catch(() => showTgToast('Copied'));
            });
          } else {
            navigator.clipboard.writeText(plain).then(() => showTgToast('Text copied to clipboard')).catch(() => showTgToast('Copied'));
          }
        }});
      }
      items.push({ icon: TG_ICONS.edit, label: 'Edit', fn: () => handleCardAction('edit', it) });
      items.push({ icon: TG_ICONS.pin, label: it.is_pinned ? 'Unpin' : 'Pin', fn: () => openPinMessageBox(it) });
      items.push({ icon: TG_ICONS.pin, label: 'Pin to Sidebar (Special Message)', fn: () => window.__tsbPinSpecialMessage && window.__tsbPinSpecialMessage(it) });
      if (hasMedia) {
        items.push({ icon: TG_ICONS.save, label: 'Download / Save As...', fn: () => handleCardAction('download', it) });
        items.push({ icon: TG_ICONS.play, label: 'Livestream', fn: () => { const b = document.getElementById('channel-btn-livestream'); if (b) b.click(); } });
        items.push({ icon: TG_ICONS.play, label: 'Add to Playlist', fn: () => { const b = document.getElementById('channel-btn-playlist'); if (b) b.click(); } });
        if (it.stream_url) {
          items.push({ icon: TG_ICONS.link, label: 'Copy Stream URL', fn: () => {
            navigator.clipboard.writeText(window.location.origin + it.stream_url).then(() => showTgToast('Stream URL copied')).catch(() => {});
          }});
        }
      }
      items.push({ icon: TG_ICONS.link, label: 'Copy Post Link', fn: () => {
        const link = `https://t.me/c/${String(it.chat_id).replace(/^-100/, '')}/${it.message_id}`;
        navigator.clipboard.writeText(link).then(() => showTgToast('Post link copied to clipboard')).catch(() => showTgToast('Link copied'));
      }});
      items.push({ icon: TG_ICONS.forward, label: 'Forward', fn: () => openForwardShareBox([it]) });
      items.push({ icon: TG_ICONS.del, label: 'Delete', danger: true, fn: () => openDeleteMessagesBox([it]) });
      items.push({ icon: TG_ICONS.select, label: selState.orderedIds.includes(Number(it.message_id)) ? 'Unselect' : 'Select', fn: () => {
        const row = document.querySelector(`.tg-msg-row[data-message-id="${it.message_id}"]`);
        if (row) row.click();
      }});
      items.push({ icon: TG_ICONS.select, label: 'Select All Messages', fn: () => { const b = document.getElementById('channel-select-all'); if (b) b.click(); } });
    }

    menu.innerHTML = '';
    items.forEach(entry => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'tsb-ctx-item' + (entry.danger ? ' danger' : '');
      btn.innerHTML = `${entry.icon}<span>${escHtml(entry.label)}</span>`;
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        wrap.classList.remove('open');
        entry.fn();
      });
      menu.appendChild(btn);
    });

    const footerTxt = fmtTgSentFooter(it.date_unix || it.date, it.edit_date);
    if (footerTxt && !multi) {
      const ft = document.createElement('div');
      ft.className = 'tsb-ctx-footer';
      ft.textContent = footerTxt;
      menu.appendChild(ft);
    }

    wrap.classList.add('open');
    const vw = window.innerWidth, vh = window.innerHeight;
    const rect = wrap.getBoundingClientRect();
    let x = e.clientX, y = e.clientY;
    if (x + rect.width > vw - 12) x = Math.max(12, vw - rect.width - 12);
    if (y + rect.height > vh - 12) y = Math.max(12, vh - rect.height - 12);
    wrap.style.left = x + 'px';
    wrap.style.top = y + 'px';
  }

  document.addEventListener('contextmenu', (e) => {
    const row = e.target && e.target.closest ? e.target.closest('.tg-msg-row') : null;
    if (!row) return;
    const mid = Number(row.dataset.messageId || 0);
    const it = tgItemCache.get(mid);
    if (!it) return;
    openTelegramContextMenu(e, it);
  }, true);

  // Issue #27, #44 & #48: Telegram Desktop-grade surgical single-message live update with
  // trailing-coalescing debounce (never drops final updateMessageContent/updateMessageEdited),
  // updates BOTH tgMasterItems AND tgSearchResults, and busts cached thumbnail URLs in-place!
  const __tsbSingleSyncDedup = new Map();
  const __tsbSingleSyncTrailing = new Map();
  async function syncSingleMessageInPlace(chatId, messageId) {
    if (!chatId || !messageId) return;
    const dedupKey = `${chatId}:${messageId}`;
    const nowTs = Date.now();
    const prevTs = __tsbSingleSyncDedup.get(dedupKey) || 0;
    if (nowTs - prevTs < 300) {
      if (!__tsbSingleSyncTrailing.has(dedupKey)) {
        const tmr = setTimeout(() => {
          __tsbSingleSyncTrailing.delete(dedupKey);
          syncSingleMessageInPlace(chatId, messageId);
        }, 320);
        __tsbSingleSyncTrailing.set(dedupKey, tmr);
      }
      return;
    }
    __tsbSingleSyncDedup.set(dedupKey, nowTs);
    try {
      const r = await _origFetch(`/api/channel-browser/item?chat_id=${encodeURIComponent(chatId)}&message_id=${encodeURIComponent(messageId)}`);
      if (!r.ok) {
        if (!__tsbInHistoryWindow) triggerSilentFeedRefresh();
        return;
      }
      const d = await r.json();
      const fresh = d && d.item ? d.item : null;
      if (!fresh || !fresh.message_id) return;
      const mid = Number(fresh.message_id);
      const revTs = Date.now();
      fresh._syncRev = revTs;
      if (fresh.thumbnail_url) {
        const baseT = String(fresh.thumbnail_url).split('?')[0];
        __tsbFailedThumbUrls.delete(fresh.thumbnail_url);
        __tsbFailedThumbUrls.delete(baseT);
      }
      tgItemCache.set(mid, fresh);
      const idx = (tgMasterItems || []).findIndex(x => Number(x.message_id) === mid);
      if (idx >= 0) {
        tgMasterItems[idx] = fresh;
      } else if (!__tsbInHistoryWindow) {
        tgMasterItems.unshift(fresh);
      }
      // Issue #48: Also update tgSearchResults in-place so active search/hashtag views repaint immediately without chat switch!
      if (Array.isArray(tgSearchResults)) {
        const sIdx = tgSearchResults.findIndex(x => Number(x.message_id) === mid);
        if (sIdx >= 0) {
          tgSearchResults[sIdx] = fresh;
        }
      }
      const feed = document.getElementById('channel-items');
      const prevScroll = feed ? feed.scrollTop : 0;
      if (typeof applyLiveFilterSortAndRender === 'function') {
        applyLiveFilterSortAndRender(true);
        if (feed) feed.scrollTop = prevScroll;
      }
      if (typeof renderDetailsInspector === 'function') {
        try { renderDetailsInspector(); } catch (_) {}
      }
      // Also surgically refresh matching sidebar search result row thumbnail & snippet if visible
      document.querySelectorAll(`.tsb-srch-row[data-mid="${mid}"], [data-search-mid="${mid}"]`).forEach(row => {
        const sn = row.querySelector('.tsb-srch-snip, .tsb-srch-text');
        if (sn) sn.textContent = (fresh.text || fresh.caption || fresh.file_name || '').slice(0, 120);
        const th = row.querySelector('img.tsb-srch-row-thumb, img.tsb-srch-thumb');
        if (fresh.thumbnail_url && fresh.has_thumbnail !== false) {
          const busted = fresh.thumbnail_url + (fresh.thumbnail_url.includes('?') ? '&' : '?') + 'v=' + revTs;
          if (th) {
            th.src = busted;
          } else if (sn && sn.parentElement) {
            const newImg = document.createElement('img');
            newImg.className = 'tsb-srch-row-thumb';
            newImg.src = busted;
            newImg.loading = 'lazy';
            newImg.alt = '';
            newImg.onerror = function() { this.remove(); };
            sn.parentElement.insertBefore(newImg, sn);
          }
        }
      });
    } catch (_) {}
  }
  window.__tsbSyncSingleMessageInPlace = syncSingleMessageInPlace;

  // Real-Time Hot-Reload via /ws WebSocket & Native WebView2 IPC (reflects changes from Telegram AND in-app instantly)
  let __tsbSyncDebounce = null;
  function triggerSilentFeedRefresh() {
    if (__tsbSyncDebounce) clearTimeout(__tsbSyncDebounce);
    __tsbSyncDebounce = setTimeout(async () => {
      try {
        if (__tsbActiveCommentItem) {
          await loadTelegramComments(__tsbActiveCommentItem);
        }
        const sel = document.getElementById('channel-select');
        const chatId = sel ? sel.value : '';
        if (!chatId) return;
        const feed = document.getElementById('channel-items');
        const prevScroll = feed ? feed.scrollTop : 0;
        const r = await _origFetch(`/api/channel-browser/items?chat_id=${encodeURIComponent(chatId)}&limit=71`);
        if (r.ok) {
          const d = await r.json();
          const arr = Array.isArray(d) ? d : (d && Array.isArray(d.items) ? d.items : null);
          if (arr) {
            tgMasterItems = arr;
            tgItemCache.clear();
            arr.forEach(x => tgItemCache.set(Number(x.message_id), x));
            if (typeof applyLiveFilterSortAndRender === 'function') applyLiveFilterSortAndRender(true);
          }
        }
      } catch (_) {}
    }, 350);
  }

  function initTgSyncWebSocket() {
    if (window.__tsbSyncWsStarted) return;
    window.__tsbSyncWsStarted = true;
    let backoff = 1000;
    function connect() {
      try {
        const proto = location.protocol === 'https:' ? 'wss://' : 'ws://';
        const ws = new WebSocket(proto + location.host + '/ws');
        ws.onopen = () => { backoff = 1000; };
        ws.onmessage = (ev) => {
          try {
            const msg = JSON.parse(ev.data);
            if (msg && msg.type === 'tg_sync') {
              const d = (msg.data && typeof msg.data === 'object') ? msg.data : msg;
              const kind = d.kind || msg.kind || '';
              const cur = getActiveChatId();
              const evtChat = Number(d.chat_id || msg.chat_id || 0);
              const evtMid = Number(d.message_id || msg.message_id || 0);
              const matchesCur = (evtChat === 0 || evtChat === cur);
              if (kind === 'edit_media' && evtMid > 0) {
                if (typeof showTgToast === 'function') showTgToast(`✓ Replaced attachment on Message #${evtMid}`, 4000);
              }
              if (kind === 'draft_updated' && d.draft) {
                if (matchesCur && typeof window.__tsbApplySyncedDraft === 'function') {
                  window.__tsbApplySyncedDraft(d.draft, true);
                }
              } else if (kind === 'updateMessageIsPinned') {
                if (matchesCur && cur) refreshPinnedMessageBar(cur);
              } else if (kind === 'updateDeleteMessages' && matchesCur && !d.from_cache && d.is_permanent !== false && Array.isArray(d.message_ids) && d.message_ids.length) {
                const delSet = new Set(d.message_ids.map(Number));
                delSet.forEach(id => tgItemCache.delete(id));
                tgMasterItems = (tgMasterItems || []).filter(x => !delSet.has(Number(x.message_id)));
                if (typeof applyLiveFilterSortAndRender === 'function') applyLiveFilterSortAndRender(true);
              } else if (matchesCur && evtMid > 0 &&
                         (kind === 'updateMessageContent' || kind === 'updateMessageEdited' ||
                          kind === 'edit' || kind === 'edit_media')) {
                // Issue #27: Mirror Telegram Desktop Session::updateEditedMessage -> Changes::messageUpdated -> in-place repaint
                // Works live EVEN when __tsbInHistoryWindow === true or search filter is active!
                syncSingleMessageInPlace(cur || evtChat, evtMid);
              } else if (kind !== 'updateMessageInteractionInfo' && matchesCur) {
                if (!__tsbInHistoryWindow) triggerSilentFeedRefresh();
                else if (evtMid > 0) syncSingleMessageInPlace(cur || evtChat, evtMid);
              }
            } else if (msg && msg.type === 'upload_sync' && msg.data) {
              if (typeof handleBackendUploadSync === 'function') handleBackendUploadSync(msg.data);
            } else if (msg && msg.type === 'upload_error' && msg.data) {
              const ed = msg.data;
              const fname = ed.file_name ? (ed.file_name + ': ') : '';
              const emsg = ed.error || 'Upload rejected by Telegram';
              if (typeof showTgToast === 'function') showTgToast('⚠ Upload Warning — ' + fname + emsg, 7500);
              if (typeof pollUploadQueue === 'function') pollUploadQueue();
            }
          } catch (_) {}
        };
        ws.onclose = () => {
          setTimeout(connect, backoff);
          backoff = Math.min(backoff * 2, 10000);
        };
        ws.onerror = () => { try { ws.close(); } catch (_) {} };
      } catch (_) {
        setTimeout(connect, 3000);
      }
    }
    connect();
  }
  setTimeout(initTgSyncWebSocket, 400);

  // =========================================================================
  // 18B. v4.16.0 1:1 Telegram SendFilesBox (boxes/send_files_box.cpp +
  //      send_files_box_reply_header.cpp) + Unified Main Composer Attach & Drop
  // =========================================================================
  function openSendFilesBox(filesArr, opts) {
    let files = Array.from(filesArr || []).filter(Boolean);
    if (!files.length) return;
    const isComment = opts && opts.context === 'comment' && __tsbActiveCommentItem;
    let sendMode = (opts && opts.defaultMode === 'media') ? 'media' : 'document';

    // Determine target chat, active reply target, and pre-filled caption from the unified composer!
    const sel = document.getElementById('channel-select');
    const targetChat = isComment
      ? (__tsbCommentThreadInfo.thread_chat_id || __tsbActiveCommentItem.chat_id)
      : Number(sel ? sel.value : 0);
    let replyToId = isComment
      ? (__tsbCommentThreadInfo.reply_to_id || __tsbCommentThreadInfo.thread_root_id || __tsbActiveCommentItem.message_id)
      : ((__tsbMainComposeMode.mode === 'reply' && __tsbMainComposeMode.item) ? Number(__tsbMainComposeMode.item.message_id) : 0);
    let replyPreview = isComment
      ? (__tsbCommentThreadInfo.reply_to_id > 0
          ? `Reply to Comment #${__tsbCommentThreadInfo.reply_to_id}: ${__tsbCommentThreadInfo.reply_to_label || ''}`
          : `Comment on Post #${__tsbActiveCommentItem.message_id}`)
      : ((__tsbMainComposeMode.mode === 'reply' && __tsbMainComposeMode.item)
          ? `Reply to ${__tsbMainComposeMode.item.sender_name || getActiveChannelTitle() || ('#' + __tsbMainComposeMode.item.message_id)} (#${__tsbMainComposeMode.item.message_id}): ${(__tsbMainComposeMode.item.text || __tsbMainComposeMode.item.file_name || 'Media').slice(0, 64)}`
          : '');

    const activeInp = isComment
      ? document.getElementById('tsb-inpane-input')
      : (document.getElementById('channel-compose-input') || document.querySelector('#view-channel-browser textarea[placeholder*="message"], #channel-msg-input, textarea[placeholder*="Write a message"]'));
    const initialCaption = activeInp ? (activeInp.value || '').trim() : '';

    const bg = ensureTgDialogHost();
    const box = document.getElementById('tsb-tg-dialog-box');

    function renderSfb() {
      const replyHtml = replyToId > 0 ? `
        <div class="tsb-sfb-reply">
          <div style="min-width:0;flex:1;">
            <div style="font-size:11.5px;font-weight:700;color:#ff7a92;">Replying with Media</div>
            <div style="font-size:12px;color:#c7d7f0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;">${escHtml(replyPreview)}</div>
          </div>
          ${!isComment ? '<button type="button" class="tsb-compose-ctx-close" id="tsb-sfb-clear-reply" title="Send without reply">✕</button>' : ''}
        </div>` : '';

      const filesHtml = files.map((f, idx) => `
        <div class="tsb-sfb-file">
          <div style="min-width:0;flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">
            <strong>${escHtml(f.name)}</strong>
            <span style="color:#8ea6cb;margin-left:6px;">${fmtBytes(f.size)}</span>
          </div>
          <button type="button" class="tsb-compose-ctx-close" data-sfb-rm="${idx}" title="Remove file">✕</button>
        </div>
      `).join('');

      box.innerHTML = `
        <div class="tsb-tg-dlg-hdr">
          <span>Send ${files.length === 1 ? 'File' : files.length + ' Files'}</span>
          <button type="button" class="tsb-compose-ctx-close" id="tsb-dlg-x" title="Close">✕</button>
        </div>
        <div class="tsb-tg-dlg-body">
          ${replyHtml}
          <div class="tsb-sfb-files">${filesHtml}</div>
          <div class="tsb-sfb-mode-row">
            <button type="button" class="tsb-sfb-mode-btn ${sendMode === 'media' ? 'active' : ''}" id="tsb-sfb-mode-media">🎬 Send as Media</button>
            <button type="button" class="tsb-sfb-mode-btn ${sendMode === 'document' ? 'active' : ''}" id="tsb-sfb-mode-doc">📄 Send as Document</button>
          </div>
          <textarea id="tsb-sfb-caption" rows="2" placeholder="Add a caption..." style="width:100%;padding:8px 11px;border-radius:8px;border:1px solid #27416f;background:#0d1a33;color:#eef4ff;font-size:13px;font-family:inherit;resize:none;outline:none;">${escHtml(initialCaption)}</textarea>
        </div>
        <div class="tsb-tg-dlg-ftr">
          <button type="button" class="tsb-tg-dlg-btn" id="tsb-dlg-cancel">Cancel</button>
          <button type="button" class="tsb-tg-dlg-btn primary" id="tsb-sfb-send">Send</button>
        </div>
      `;

      box.querySelector('#tsb-dlg-x')?.addEventListener('click', closeTgDialog);
      box.querySelector('#tsb-dlg-cancel')?.addEventListener('click', closeTgDialog);
      box.querySelector('#tsb-sfb-clear-reply')?.addEventListener('click', () => {
        replyToId = 0; replyPreview = ''; renderSfb();
      });
      box.querySelector('#tsb-sfb-mode-media')?.addEventListener('click', () => { sendMode = 'media'; renderSfb(); });
      box.querySelector('#tsb-sfb-mode-doc')?.addEventListener('click', () => { sendMode = 'document'; renderSfb(); });
      box.querySelectorAll('[data-sfb-rm]').forEach(btn => {
        btn.addEventListener('click', () => {
          files.splice(Number(btn.getAttribute('data-sfb-rm')), 1);
          if (!files.length) closeTgDialog(); else renderSfb();
        });
      });
      box.querySelector('#tsb-sfb-send')?.addEventListener('click', async () => {
        if (!targetChat) { showTgToast('Select a channel first'); return; }
        const cap = (box.querySelector('#tsb-sfb-caption')?.value || '').trim();
        closeTgDialog();
        if (activeInp) activeInp.value = '';
        if (isComment) {
          __tsbCommentThreadInfo.reply_to_id = 0;
          __tsbCommentThreadInfo.reply_to_label = '';
          updateInPaneCommentComposeBar();
        } else {
          clearMainComposeMode();
        }
        if (typeof window.__tsbEnqueueLocalUploads === 'function') {
          window.__tsbEnqueueLocalUploads(files, {
            chatId: targetChat,
            replyToId,
            sendMode,
            caption: cap,
            isComment
          });
          showTgToast(`Queued ${files.length} file(s)${replyToId > 0 ? ' as reply #' + replyToId : ''} (single-file disk cache)`);
        }
      });
    }

    bg.classList.add('open');
    renderSfb();
  }

  function ensureUnifiedMainAttachAndDrop() {
    const inp = document.querySelector('#channel-compose-input, #view-channel-browser textarea[placeholder*="message"], #channel-msg-input, textarea[placeholder*="Write a message"]');
    if (inp && !document.getElementById('tsb-main-attach-btn')) {
      let pick = document.getElementById('tsb-main-file-pick');
      if (!pick) {
        pick = document.createElement('input');
        pick.type = 'file'; pick.id = 'tsb-main-file-pick'; pick.multiple = true; pick.style.display = 'none';
        document.body.appendChild(pick);
      }
      const btn = document.createElement('button');
      btn.type = 'button'; btn.id = 'tsb-main-attach-btn'; btn.className = 'tsb-attach-btn';
      btn.title = 'Attach media or files (supports Reply with Media)';
      btn.innerHTML = '<svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M21.44 11.05l-9.19 9.19a6 6 0 0 1-8.49-8.49l9.19-9.19a4 4 0 0 1 5.66 5.66l-9.2 9.19a2 2 0 0 1-2.83-2.83l8.49-8.48"/></svg>';
      inp.parentElement?.insertBefore(btn, inp);
      btn.addEventListener('click', () => pick.click());
      pick.addEventListener('change', () => {
        if (pick.files && pick.files.length) {
          openSendFilesBox(Array.from(pick.files), { context: 'main', defaultMode: 'document' });
        }
        pick.value = '';
      });
    }

    // Unified capture-phase drag & drop over the entire Items List feed+composer pane!
    const view = document.getElementById('channel-items')?.closest('.page, section, [id^="page-"], [id^="view-"]') || document.getElementById('view-channel-browser') || document.getElementById('page-channel');
    if (view && !view.dataset.tsbUnifiedDrop) {
      view.dataset.tsbUnifiedDrop = '1';
      const stage = getScopedFeedStage();
      let ov = document.getElementById('tsb-main-split-drop');
      if (!ov && stage) {
        ov = document.createElement('div');
        ov.id = 'tsb-main-split-drop';
        ov.innerHTML = `
          <div class="tsb-split-zone zone-media" data-drop-mode="media">
            <div>🎬 Drop here to Send as Media</div>
            <div class="tsb-split-zone-sub">Opens SendFilesBox (preserves active Reply &amp; Caption)</div>
          </div>
          <div class="tsb-split-zone zone-doc" data-drop-mode="document">
            <div>📄 Drop here to Send as Document</div>
            <div class="tsb-split-zone-sub">Original uncompressed file · Preserves active Reply &amp; Caption</div>
          </div>`;
        stage.appendChild(ov);
      }
      const hasFiles = (dt) => !!(dt && dt.types && Array.from(dt.types).some(t => t === 'Files' || t === 'application/x-moz-file'));
      const showOv = () => {
        const o = document.getElementById('tsb-main-split-drop');
        if (o) o.classList.add('active');
      };
      const hideOv = () => {
        const o = document.getElementById('tsb-main-split-drop');
        if (o) {
          o.classList.remove('active');
          o.querySelectorAll('.tsb-split-zone').forEach(z => z.classList.remove('zone-hover'));
        }
      };
      // Neutralize legacy app.js window capture guard (which called stopPropagation() on drop outside hidden #channel-drop-zone)
      if (typeof window.handleGlobalFileDragCapture === 'function') {
        ['dragenter', 'dragover', 'dragleave', 'drop'].forEach((ev) => {
          window.removeEventListener(ev, window.handleGlobalFileDragCapture, true);
        });
      }
      const isChannelViewActive = () => {
        if (__tsbActiveCommentItem) return false;
        const p = document.getElementById('page-channel') || view;
        if (!p) return false;
        const st = getComputedStyle(p);
        return st.display !== 'none' && st.visibility !== 'hidden';
      };
      // Safety fallback: clicking the overlay dismisses it if an OS drag was cancelled outside WebView2
      ov?.addEventListener('click', hideOv);
      const isSfbOpen = () => !!document.getElementById('tsb-sfb-backdrop')?.classList.contains('open');
      // v4.35.0 Fix: Detect Upload Queue modal or ANY other open modal/dialog/overlay (except SendFilesBox)
      // so background Items List drag/drop zones NEVER bleed through while the GUI is focused elsewhere!
      window.__tsbIsBlockingModalOpen = function() {
        const ids = [
          'tsb-upload-popup-bg', 'tsb-picker-bg', 'tsb-auth-backdrop',
          'tsb-lightbox-bg', 'tsb-comment-backdrop', 'tsb-special-modal-bg',
          'tsb-tg-dlg-bg', 'tsb-fwd-bg'
        ];
        for (const id of ids) {
          const el = document.getElementById(id);
          if (el && (el.classList.contains('open') || getComputedStyle(el).display !== 'none' && getComputedStyle(el).visibility !== 'hidden' && Number(getComputedStyle(el).opacity || 1) > 0.05 && el.offsetWidth > 0 && el.offsetHeight > 0)) {
            if (el.classList.contains('open')) return true;
          }
        }
        const anyOpen = document.querySelector('.tsb-modal-bg.open, .tsb-popup-bg.open, .modal.open, #tsb-upload-popup-bg.open');
        if (anyOpen && anyOpen.id !== 'tsb-sfb-backdrop') return true;
        return false;
      };
      const setSfbDragHighlight = (on) => {
        const m = document.getElementById('tsb-sfb-modal');
        if (m) m.classList.toggle('sfb-drag-over', !!on);
      };
      window.addEventListener('dragenter', (e) => {
        if (!hasFiles(e.dataTransfer)) return;
        if (isSfbOpen()) {
          // Point 7: NEVER show background Telegram UI drag sections when SendFilesBox is open!
          e.preventDefault();
          e.stopImmediatePropagation();
          hideOv();
          setSfbDragHighlight(true);
          return;
        }
        if (window.__tsbIsBlockingModalOpen() || !isChannelViewActive()) {
          e.preventDefault();
          e.stopImmediatePropagation();
          hideOv();
          document.querySelectorAll('.drag-active').forEach(el => el.classList.remove('drag-active'));
          return;
        }
        e.preventDefault();
        e.stopImmediatePropagation();
        showOv();
      }, true);
      window.addEventListener('dragover', (e) => {
        if (!hasFiles(e.dataTransfer)) return;
        if (isSfbOpen()) {
          e.preventDefault();
          e.stopImmediatePropagation();
          try { e.dataTransfer.dropEffect = 'copy'; } catch (_) {}
          hideOv();
          setSfbDragHighlight(true);
          return;
        }
        if (window.__tsbIsBlockingModalOpen() || !isChannelViewActive()) {
          e.preventDefault();
          e.stopImmediatePropagation();
          try { e.dataTransfer.dropEffect = 'none'; } catch (_) {}
          hideOv();
          document.querySelectorAll('.drag-active').forEach(el => el.classList.remove('drag-active'));
          return;
        }
        e.preventDefault();
        e.stopImmediatePropagation();
        try { e.dataTransfer.dropEffect = 'copy'; } catch (_) {}
        showOv();
        const o = document.getElementById('tsb-main-split-drop');
        if (!o) return;
        const rect = o.getBoundingClientRect();
        const isTop = (e.clientY - rect.top) < (rect.height / 2);
        o.querySelector('.zone-media')?.classList.toggle('zone-hover', isTop);
        o.querySelector('.zone-doc')?.classList.toggle('zone-hover', !isTop);
      }, true);
      window.addEventListener('dragleave', (e) => {
        const leftWin = (!e.relatedTarget) || (e.clientX <= 0 || e.clientY <= 0 || e.clientX >= window.innerWidth || e.clientY >= window.innerHeight);
        if (leftWin) { hideOv(); setSfbDragHighlight(false); }
      }, true);
      window.addEventListener('drop', (e) => {
        const sfbOpen = !!document.getElementById('tsb-sfb-backdrop')?.classList.contains('open');
        if (!sfbOpen && (window.__tsbIsBlockingModalOpen() || !isChannelViewActive())) {
          e.preventDefault();
          e.stopImmediatePropagation();
          hideOv();
          return;
        }
        const files = e.dataTransfer ? e.dataTransfer.files : null;
        e.preventDefault();
        e.stopImmediatePropagation();
        hideOv();
        setSfbDragHighlight(false);
        if (!files || !files.length) return;
        if (typeof window.__tsbHandleUnifiedFileDrop === 'function') {
          window.__tsbHandleUnifiedFileDrop(Array.from(files));
        } else if (typeof window.__tsbAppendToSendFilesBox === 'function') {
          window.__tsbAppendToSendFilesBox(Array.from(files));
        }
      }, true);
      window.addEventListener('dragend', hideOv);
      window.addEventListener('blur', hideOv);
      document.addEventListener('keydown', (e) => { if (e.key === 'Escape') hideOv(); });
    }
  }
  setInterval(ensureUnifiedMainAttachAndDrop, 500);


  // =========================================================================
  // 19. v4.14.0 Strict Allowed Chats Picker + Hot-Reload + Empty-List Spinner Fix
  // =========================================================================
  let __tsbPickerChats = [];

  function fixStuckEmptyChannelSpinner(channelsArr) {
    if (Array.isArray(channelsArr) && channelsArr.length === 0) {
      const feed = document.getElementById('channel-items');
      if (feed && !feed.querySelector('.tg-msg-row')) {
        feed.innerHTML = `
          <div class="empty-state" style="padding:36px 20px;text-align:center;">
            <h3 style="margin:0 0 8px 0;color:#eef4ff;">No allowed channels selected</h3>
            <p style="margin:0 0 14px 0;color:#8ea6cb;font-size:13px;">
              Only explicitly selected channels, groups, or chats appear here. Choose which chats to allow in Settings.
            </p>
            <button type="button" class="tsb-btn-primary" id="tsb-empty-pick-chats-btn">Pick Allowed Chats</button>
          </div>`;
        const b = document.getElementById('tsb-empty-pick-chats-btn');
        if (b) b.addEventListener('click', () => openAllowedChatsPicker());
      }
    }
  }

  // Intercept /api/channel-browser/channels (empty-list spinner fix) AND /api/config/userbot-allowed-chats/resolve (instant hot-reload)
  const _v414PrevFetch = window.fetch.bind(window);
  window.fetch = async function (input, init) {
    const resp = await _v414PrevFetch(input, init);
    try {
      const url = typeof input === 'string' ? input : (input && input.url ? input.url : '');
      if (url.includes('/api/channel-browser/channels') && resp.ok) {
        resp.clone().json().then(d => {
          const arr = Array.isArray(d) ? d : (d && Array.isArray(d.channels) ? d.channels : null);
          if (arr && arr.length === 0) setTimeout(() => fixStuckEmptyChannelSpinner(arr), 80);
        }).catch(() => {});
      }
      if ((url.includes('/api/config/userbot-allowed-chats/resolve') || url.includes('/api/config/userbot-settings')) && resp.ok) {
        const method = (init && init.method) ? String(init.method).toUpperCase() : 'GET';
        if (method === 'POST' || method === 'PUT') {
          setTimeout(() => {
            const ref = document.getElementById('channel-refresh-btn');
            if (ref) ref.click();
          }, 250);
        }
      }
    } catch (_) {}
    return resp;
  };

  function ensureAllowedChatsPickerModal() {
    if (document.getElementById('tsb-chats-picker-bg')) return;
    const bg = document.createElement('div');
    bg.id = 'tsb-chats-picker-bg';
    bg.innerHTML = `
      <div class="tsb-cp-win" role="dialog" aria-modal="true">
        <div class="tsb-cp-hdr">
          <h3>Select Allowed Channels, Groups &amp; Chats</h3>
          <button type="button" class="tsb-live-close" id="tsb-cp-close" title="Close">✕</button>
        </div>
        <div class="tsb-cp-bar">
          <input type="text" class="tsb-cp-search" id="tsb-cp-search" placeholder="Filter by chat name or ID...">
          <button type="button" class="tsb-btn-sec" id="tsb-cp-sel-none">Clear All</button>
        </div>
        <div class="tsb-cp-list" id="tsb-cp-list"><div style="color:#8ea6cb;padding:24px;text-align:center;">Loading your Telegram chats...</div></div>
        <div class="tsb-cp-ftr">
          <span id="tsb-cp-count" style="font-size:12.5px;color:#93c5fd;">0 selected</span>
          <div style="display:flex;gap:8px;">
            <button type="button" class="tsb-btn-sec" id="tsb-cp-cancel">Cancel</button>
            <button type="button" class="tsb-btn-primary" id="tsb-cp-save">Save Selected Chats</button>
          </div>
        </div>
      </div>
    `;
    document.body.appendChild(bg);
    const closeFn = () => bg.classList.remove('open');
    bg.querySelector('#tsb-cp-close').addEventListener('click', closeFn);
    bg.querySelector('#tsb-cp-cancel').addEventListener('click', closeFn);
    bg.addEventListener('click', (e) => { if (e.target === bg) closeFn(); });
    bg.querySelector('#tsb-cp-search').addEventListener('input', () => renderAllowedChatsPickerList());
    bg.querySelector('#tsb-cp-sel-none').addEventListener('click', () => {
      for (const c of __tsbPickerChats) c.allowed = false;
      renderAllowedChatsPickerList();
    });
    bg.querySelector('#tsb-cp-save').addEventListener('click', async () => {
      const selectedIds = __tsbPickerChats.filter(c => c.allowed).map(c => String(c.td_chat_id));
      const csv = selectedIds.join(',');
      const ta = document.getElementById('userbot-allowed-chats');
      if (ta) {
        ta.value = csv;
        ta.dispatchEvent(new Event('input', { bubbles: true }));
      }
      try {
        await _origFetch('/api/config/userbot-allowed-chats/resolve', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ value: csv })
        });
      } catch (_) {}
      closeFn();
      const ref = document.getElementById('channel-refresh-btn');
      if (ref) ref.click();
    });
  }

  function renderAllowedChatsPickerList() {
    const listEl = document.getElementById('tsb-cp-list');
    const cntEl = document.getElementById('tsb-cp-count');
    const q = (document.getElementById('tsb-cp-search')?.value || '').trim().toLowerCase();
    if (!listEl) return;
    const selCount = __tsbPickerChats.filter(c => c.allowed).length;
    if (cntEl) cntEl.textContent = `${selCount} selected (only these will appear in Items List)`;
    const filtered = __tsbPickerChats.filter(c => !q || String(c.title || '').toLowerCase().includes(q) || String(c.td_chat_id || '').includes(q));
    if (!filtered.length) {
      listEl.innerHTML = '<div style="color:#8ea6cb;padding:24px;text-align:center;">No matching chats found.</div>';
      return;
    }
    listEl.innerHTML = '';
    for (const c of filtered) {
      const row = document.createElement('label');
      row.className = 'tsb-cp-row';
      row.innerHTML = `
        <input type="checkbox" ${c.allowed ? 'checked' : ''}>
        <div style="flex:1;min-width:0;">
          <div class="tsb-cp-title">${escHtml(c.title || ('Chat ' + c.chat_id))}</div>
          <div class="tsb-cp-id">${escHtml(String(c.td_chat_id))}</div>
        </div>
        <span class="tsb-cp-kind">${escHtml(c.kind || 'chat')}</span>
      `;
      const cb = row.querySelector('input[type="checkbox"]');
      cb.addEventListener('change', () => {
        c.allowed = cb.checked;
        if (cntEl) cntEl.textContent = `${__tsbPickerChats.filter(x => x.allowed).length} selected (only these will appear in Items List)`;
      });
      listEl.appendChild(row);
    }
  }

  async function openAllowedChatsPicker() {
    ensureAllowedChatsPickerModal();
    const bg = document.getElementById('tsb-chats-picker-bg');
    const listEl = document.getElementById('tsb-cp-list');
    if (listEl) listEl.innerHTML = '<div style="color:#8ea6cb;padding:24px;text-align:center;">Loading your Telegram chats...</div>';
    bg.classList.add('open');
    try {
      const r = await _origFetch('/api/channel-browser/account-chats');
      const d = await r.json();
      __tsbPickerChats = (d && Array.isArray(d.chats)) ? d.chats : [];
      renderAllowedChatsPickerList();
    } catch (_) {
      if (listEl) listEl.innerHTML = '<div style="color:#fca5a5;padding:24px;text-align:center;">Connect your Telegram Userbot account first to browse your chats.</div>';
    }
  }

  function ensurePickAllowedChatsButton() {
    const resBtn = document.getElementById('userbot-allowed-resolve-btn');
    if (!resBtn || !resBtn.parentElement || document.getElementById('tsb-pick-allowed-chats-btn')) return;
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.id = 'tsb-pick-allowed-chats-btn';
    btn.className = 'tsb-btn-primary';
    btn.style.marginLeft = '8px';
    btn.textContent = 'Pick Allowed Chats';
    btn.addEventListener('click', openAllowedChatsPicker);
    resBtn.insertAdjacentElement('afterend', btn);
  }

  setInterval(() => {
    renameChannelBrowserToItemsList();
    bindCommittedSearchControls();
    bindLivestreamUrlPopup();
    ensurePickAllowedChatsButton();
  }, 400);


  // =========================================================================
  // 20. v4.19.0 1:1 Telegram Upload Engine (Single-Active-File Staging Cache,
  //     Rapid Metadata Scanner, Optimistic Local Messages, Instant WS Queue)
  //     + Telegram Rich Text Formatting (Ctrl+B/I/U/Shift+X/M/P/K + Toolbar)
  // =========================================================================
  window.__tsbLocalUploadQueue = window.__tsbLocalUploadQueue || [];
  let __tsbLocalSeq = 0;
  let __tsbPumpBusy = false;
  let __tsbActiveXhr = null;
  let __tsbLastBackendSnap = { jobs: [], remaining_count: 0, completed_count: 0, failed_count: 0, current: null };

  function scanLocalFileMetadata(file) {
    return new Promise((resolve) => {
      const name = (file && file.name) || '';
      const ext = name.includes('.') ? name.split('.').pop().toLowerCase() : '';
      const meta = { width: 0, height: 0, duration: 0, thumbUrl: '', kind: 'document' };
      if (!file) { resolve(meta); return; }

      if (['jpg', 'jpeg', 'png', 'webp', 'bmp', 'gif'].includes(ext)) {
        meta.kind = 'photo';
        try {
          const u = URL.createObjectURL(file);
          meta.thumbUrl = u;
          const img = new Image();
          const timer = setTimeout(() => resolve(meta), 900);
          img.onload = () => {
            clearTimeout(timer);
            meta.width = img.naturalWidth || 0;
            meta.height = img.naturalHeight || 0;
            resolve(meta);
          };
          img.onerror = () => { clearTimeout(timer); resolve(meta); };
          img.src = u;
        } catch (_) { resolve(meta); }
        return;
      }

      if (['mp4', 'mkv', 'mov', 'webm', 'avi', 'm4v'].includes(ext)) {
        meta.kind = 'video';
        try {
          const u = URL.createObjectURL(file);
          const v = document.createElement('video');
          v.muted = true;
          v.preload = 'metadata';
          let done = false;
          const finish = () => {
            if (done) return;
            done = true;
            try { URL.revokeObjectURL(u); } catch (_) {}
            resolve(meta);
          };
          const timer = setTimeout(finish, 1200);
          v.onloadedmetadata = () => {
            meta.width = v.videoWidth || 0;
            meta.height = v.videoHeight || 0;
            meta.duration = isFinite(v.duration) ? Math.round(v.duration) : 0;
            try { v.currentTime = Math.min(0.5, (v.duration || 0) * 0.1); } catch (_) { clearTimeout(timer); finish(); }
          };
          v.onseeked = () => {
            try {
              const cw = 160, ch = Math.max(60, Math.round((meta.height && meta.width) ? (160 * meta.height / meta.width) : 90));
              const c = document.createElement('canvas');
              c.width = cw; c.height = ch;
              c.getContext('2d').drawImage(v, 0, 0, cw, ch);
              meta.thumbUrl = c.toDataURL('image/jpeg', 0.72);
            } catch (_) {}
            clearTimeout(timer);
            finish();
          };
          v.onerror = () => { clearTimeout(timer); finish(); };
          v.src = u;
        } catch (_) { resolve(meta); }
        return;
      }

      if (['mp3', 'flac', 'ogg', 'wav', 'm4a', 'aac', 'opus'].includes(ext)) {
        meta.kind = 'audio';
        try {
          const u = URL.createObjectURL(file);
          const a = document.createElement('audio');
          a.preload = 'metadata';
          const timer = setTimeout(() => { try { URL.revokeObjectURL(u); } catch (_) {} resolve(meta); }, 900);
          a.onloadedmetadata = () => {
            clearTimeout(timer);
            meta.duration = isFinite(a.duration) ? Math.round(a.duration) : 0;
            try { URL.revokeObjectURL(u); } catch (_) {}
            resolve(meta);
          };
          a.onerror = () => { clearTimeout(timer); try { URL.revokeObjectURL(u); } catch (_) {} resolve(meta); };
          a.src = u;
        } catch (_) { resolve(meta); }
        return;
      }

      resolve(meta);
    });
  }

  function buildMergedUploadSnapshot() {
    const b = __tsbLastBackendSnap || { jobs: [], remaining_count: 0, completed_count: 0, failed_count: 0, current: null };
    const backendJobs = Array.isArray(b.jobs) ? b.jobs : [];
    const mappedIds = new Set(backendJobs.map(j => String(j.id)));
    const localPending = (window.__tsbLocalUploadQueue || []).filter(item => {
      if (item.status === 'cancelled' || item.status === 'completed') return false;
      if (item.serverJobId && mappedIds.has(String(item.serverJobId))) return false;
      return true;
    });

    const mergedJobs = [];
    let seqBase = backendJobs.reduce((m, j) => Math.max(m, Number(j.seq || 0)), 0);
    // Active/completed backend jobs first, then local FIFO tail (0 B disk cache until their turn)
    backendJobs.forEach(bj => {
      const loc = (window.__tsbLocalUploadQueue || []).find(x => x.serverJobId && String(x.serverJobId) === String(bj.id));
      mergedJobs.push(Object.assign({}, bj, {
        thumbnail_url: (loc && loc.meta && loc.meta.thumbUrl) || bj.thumbnail_url || '',
        width: (loc && loc.meta && loc.meta.width) || bj.width || 0,
        height: (loc && loc.meta && loc.meta.height) || bj.height || 0,
        duration: (loc && loc.meta && loc.meta.duration) || bj.duration || 0
      }));
    });
    localPending.forEach(loc => {
      seqBase += 1;
      mergedJobs.push({
        id: loc.clientId,
        seq: seqBase,
        file_name: loc.file.name,
        caption: loc.caption || '',
        send_mode: loc.sendMode,
        total_bytes: loc.file.size || 0,
        uploaded_bytes: loc.stagedBytes || 0,
        progress_pct: loc.status === 'staging' ? (loc.stagePct || 0) : 0,
        status: loc.status === 'staging' ? 'uploading' : (loc.status === 'failed' ? 'failed' : 'queued'),
        error: loc.status === 'staging' ? 'Staging active file to disk...' : (loc.status === 'failed' ? (loc.error || 'Upload failed') : 'Queued in memory (0 B disk cache)'),
        group_id: loc.groupId || '',
        group_index: Number(loc.groupIndex || 0),
        group_total: Number(loc.groupTotal || 0),
        group_media: !!loc.groupId,
        thumbnail_url: (loc.meta && loc.meta.thumbUrl) || '',
        width: (loc.meta && loc.meta.width) || 0,
        height: (loc.meta && loc.meta.height) || 0,
        duration: (loc.meta && loc.meta.duration) || 0,
        is_local_only: true
      });
    });

    const active = mergedJobs.find(j => j.status === 'uploading') || mergedJobs.find(j => j.status === 'queued') || null;
    const rem = mergedJobs.filter(j => j.status === 'uploading' || j.status === 'queued' || j.status === 'retrying').length;
    const done = mergedJobs.filter(j => j.status === 'completed').length;
    const fail = mergedJobs.filter(j => j.status === 'failed' || j.status === 'cancelled').length;
    return {
      jobs: mergedJobs,
      remaining_count: rem,
      completed_count: done,
      failed_count: fail,
      wire_tx_bps: Number(b.wire_tx_bps || 0),
      wire_batch_tx_bytes: Number(b.wire_batch_tx_bytes || 0),
      current: active
    };
  }

  function renderOptimisticUploadRows() {
    const feed = document.getElementById('channel-items');
    if (!feed) return;
    // v4.30.0 Item 4 Fix: Never inject unuploaded files prematurely into chat item list; keep strictly in Upload Queue until Telegram confirms!
    feed.querySelectorAll('.tg-msg-row.tsb-optimistic').forEach(el => el.remove());
    return;
    const sel = document.getElementById('channel-select');
    const activeChat = Number(sel ? sel.value : 0);

    const activeEntries = (window.__tsbLocalUploadQueue || []).filter(item => {
      if (item.isComment) return false;
      if (item.status === 'completed' || item.status === 'cancelled') return false;
      if (activeChat && item.chatId && Number(item.chatId) !== activeChat) return false;
      return true;
    });
    if (!activeEntries.length) return;

    const frag = document.createDocumentFragment();
    activeEntries.forEach((item) => {
      const row = document.createElement('div');
      row.className = 'tg-msg-row tsb-optimistic';
      row.dataset.clientUploadId = item.clientId;
      const meta = item.meta || {};
      const ext = (item.file.name.includes('.') ? item.file.name.split('.').pop().toUpperCase() : 'FILE');
      const badges = [];
      if (meta.width && meta.height) badges.push(`${meta.width}×${meta.height}`);
      if (meta.duration) badges.push(fmtDuration(meta.duration));
      badges.push(fmtBytes(item.file.size));
      badges.push(ext);
      const pct = item.status === 'uploading'
        ? Math.round(item.uploadPct || 0)
        : (item.status === 'staging' ? Math.round(item.stagePct || 0) : 0);
      const statusLabel = item.status === 'uploading'
        ? `Uploading ${pct}%`
        : (item.status === 'staging' ? `Staging ${pct}%` : 'Queued (0 B disk cache)');
      const pillCls = item.status === 'uploading' ? '' : (item.status === 'staging' ? 'staging' : 'queued');
      const thumbHtml = meta.thumbUrl
        ? `<img src="${escHtml(meta.thumbUrl)}" alt="" />`
        : (meta.kind === 'video' ? '🎬' : (meta.kind === 'photo' ? '🖼️' : '📄'));

      row.innerHTML = `
        <div class="tsb-opt-thumb">${thumbHtml}</div>
        <div class="tg-msg-body" style="flex:1;min-width:0;">
          <div style="display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap;">
            <div style="font-size:12.5px;font-weight:700;color:#eef4ff;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">
              ${escHtml(item.file.name)}
              <span class="tsb-opt-pill ${pillCls}">${escHtml(statusLabel)}</span>
            </div>
            <button type="button" class="tg-act-btn del tsb-opt-cancel" data-cid="${escHtml(item.clientId)}" title="Cancel upload">Cancel</button>
          </div>
          <div style="font-size:11.5px;color:#8ea6cb;margin-top:2px;">
            ${badges.map(b => `<span style="margin-right:8px;">${escHtml(b)}</span>`).join('')}
            ${item.replyToId > 0 ? `<span style="color:#ff7a92;">↩ Reply #${item.replyToId}</span>` : ''}
          </div>
          ${item.caption ? `<div style="font-size:12.5px;color:#dbeafe;margin-top:4px;">${escHtml(item.caption)}</div>` : ''}
          <div class="tsb-opt-bar"><div class="tsb-opt-bar-fill ${pillCls}" style="width:${Math.max(item.status === 'queued' ? 4 : 2, Math.min(100, pct))}%;"></div></div>
        </div>
      `;
      row.querySelector('.tsb-opt-cancel')?.addEventListener('click', () => cancelLocalOrServerUpload(item.clientId));
      frag.appendChild(row);
    });
    // Append at the BOTTOM of the message list 1:1 like Telegram!
    feed.appendChild(frag);
  }

  function refreshUnifiedUploadUI() {
    renderUploadQueue(buildMergedUploadSnapshot());
    renderOptimisticUploadRows();
  }

  function cancelLocalOrServerUpload(id) {
    const sid = String(id || '');
    if (!sid) return;
    // 1. Instant optimistic cancel AND removal from local FIFO queue (<1ms)
    const loc = (window.__tsbLocalUploadQueue || []).find(x => x.clientId === sid || (x.serverJobId && String(x.serverJobId) === sid));
    let serverIdToCancel = sid;
    if (loc) {
      const wasStaging = (loc.status === 'staging');
      loc.status = 'cancelled';
      if (wasStaging && __tsbActiveXhr) {
        try { __tsbActiveXhr.abort(); } catch (_) {}
      }
      serverIdToCancel = loc.serverJobId ? String(loc.serverJobId) : '';
      window.__tsbLocalUploadQueue = (window.__tsbLocalUploadQueue || []).filter(x => x !== loc);
    }
    // 2. Fire async backend cancel+remove IMMEDIATELY so it can never be blocked by UI repaint
    if (serverIdToCancel) {
      _origFetch('/api/channel-browser/uploads/cancel', {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ id: serverIdToCancel })
      }).then(r => r.ok ? r.json() : null).then(d => {
        if (d && d.queue && typeof handleBackendUploadSync === 'function') handleBackendUploadSync(d.queue);
      }).catch(() => {});
    }
    // 3. Instant optimistic REMOVAL from BOTH cached backend snapshots (<1ms)
    const removeJobFromSnap = (snap) => {
      if (snap && Array.isArray(snap.jobs)) {
        snap.jobs = snap.jobs.filter(j => !(sid === 'all' || String(j.id) === sid || (serverIdToCancel && String(j.id) === serverIdToCancel)));
        snap.active_count = snap.jobs.filter(j => j.status === 'uploading').length;
        snap.queued_count = snap.jobs.filter(j => j.status === 'queued' || j.status === 'retrying').length;
        snap.completed_count = snap.jobs.filter(j => j.status === 'completed').length;
        snap.failed_count = snap.jobs.filter(j => j.status === 'failed' || j.status === 'cancelled').length;
        snap.remaining_count = snap.active_count + snap.queued_count;
      }
    };
    removeJobFromSnap(__tsbLastBackendSnap);
    removeJobFromSnap(lastQueueSnap);
    // 4. Instant synchronous DOM removal of the clicked row (<1ms)
    try {
      const row = Array.from(document.querySelectorAll("#tsb-uq-list .tsb-uq-item")).find(el => el.getAttribute("data-job-id") === sid);
      if (row) row.remove();
    } catch (_) {}
    // 5. Synchronous UI repaint + advance queue
    try { refreshUnifiedUploadUI(); } catch (_) {}
    try { pumpLocalUploadQueue(); } catch (_) {}
  }
  window.__tsbCancelUpload = cancelLocalOrServerUpload;

  // Instant window capture-phase Upload Queue "×" cancel handler for BOTH local AND server jobs (<2ms!)
  const __tsbCancelDedupe = new Map();
  function __tsbHandleUqCancelEvent(e) {
    const target = (e.target && e.target.nodeType === 1) ? e.target : (e.target && e.target.parentElement);
    const btn = target && target.closest ? target.closest('.tsb-uq-cancel, [data-cancel-id]') : null;
    if (!btn) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    const cid = btn.getAttribute('data-cancel-id') || '';
    if (!cid) return;
    const now = Date.now();
    if (__tsbCancelDedupe.has(cid) && (now - __tsbCancelDedupe.get(cid)) < 350) return;
    __tsbCancelDedupe.set(cid, now);
    btn.disabled = true;
    cancelLocalOrServerUpload(cid);
  }
  window.addEventListener('pointerdown', __tsbHandleUqCancelEvent, true);
  window.addEventListener('click', __tsbHandleUqCancelEvent, true);

  function handleBackendUploadSync(snap) {
    if (!snap || typeof snap !== 'object') return;
    // v4.35.0 Fix: Drop stale in-flight polls or SSE upload_sync events from BEFORE Clear Queue!
    if (window.__tsbClearInFlight) return;
    const sRev = Number(snap.queue_rev || 0);
    const sGen = Number(snap.cancel_gen || 0);
    if (sGen > 0 && sGen < (window.__tsbMinCancelGen || 0)) return;
    if (sRev > 0 && sRev < (window.__tsbMinQueueRev || 0)) return;
    if (sGen > (window.__tsbMinCancelGen || 0)) window.__tsbMinCancelGen = sGen;
    if (sRev > (window.__tsbMinQueueRev || 0)) window.__tsbMinQueueRev = sRev;
    __tsbLastBackendSnap = snap;
    const jobs = Array.isArray(snap.jobs) ? snap.jobs : [];
    const backendIds = new Set(jobs.map(j => String(j.id)));
    if (Array.isArray(window.__tsbLocalUploadQueue)) {
      window.__tsbLocalUploadQueue = window.__tsbLocalUploadQueue.filter(loc => !loc.serverJobId || backendIds.has(String(loc.serverJobId)));
    }
    let anyJustCompleted = false;
    (window.__tsbLocalUploadQueue || []).forEach(loc => {
      if (!loc.serverJobId) return;
      const bj = jobs.find(j => String(j.id) === String(loc.serverJobId));
      if (!bj) return;
      loc.uploadedBytes = bj.uploaded_bytes || 0;
      loc.uploadPct = bj.progress_pct || 0;
      if (bj.status === 'completed' && loc.status !== 'completed') {
        loc.status = 'completed';
        anyJustCompleted = true;
        if (loc.meta && loc.meta.thumbUrl && loc.meta.thumbUrl.startsWith('blob:')) {
          try { URL.revokeObjectURL(loc.meta.thumbUrl); } catch (_) {}
        }
      } else if (bj.status === 'failed' || bj.status === 'cancelled') {
        loc.status = bj.status;
      } else if (bj.status === 'uploading') {
        loc.status = 'uploading';
      }
    });
    refreshUnifiedUploadUI();
    if (anyJustCompleted) {
      triggerSilentFeedRefresh();
      pumpLocalUploadQueue();
    } else {
      // Check if active item finished or failed so next queued file can stage!
      const activeServer = jobs.some(j => j.status === 'uploading' || j.status === 'queued' || j.status === 'retrying');
      if (!activeServer) pumpLocalUploadQueue();
    }
  }

  function pumpLocalUploadQueue() {
    const maxConc = Math.max(1, Math.min(8, Number(window.__tsbMaxConcurrentUploads || 4)));
    const localActive = (window.__tsbLocalUploadQueue || []).filter(x => x.status === 'staging' || x.status === 'uploading').length;
    if (localActive >= maxConc) return;

    const nextItem = (window.__tsbLocalUploadQueue || []).find(x => x.status === 'queued');
    if (!nextItem) return;

    nextItem.status = 'staging';
    nextItem.stagePct = 0;
    refreshUnifiedUploadUI();

    const fd = new FormData();
    fd.append('chat_id', String(nextItem.chatId));
    if (nextItem.replyToId > 0) fd.append('reply_to_message_id', String(nextItem.replyToId));
    fd.append('send_mode', nextItem.sendMode);
    fd.append('caption', nextItem.caption || '');
    if (nextItem.groupId) {
      fd.append('group_id', String(nextItem.groupId));
      fd.append('group_index', String(nextItem.groupIndex || 0));
      fd.append('group_total', String(nextItem.groupTotal || 0));
    }
    if (nextItem.meta && nextItem.meta.width) fd.append('width', String(nextItem.meta.width));
    if (nextItem.meta && nextItem.meta.height) fd.append('height', String(nextItem.meta.height));
    if (nextItem.meta && nextItem.meta.duration) fd.append('duration', String(nextItem.meta.duration));
    fd.append('file', nextItem.file, nextItem.file.name);

    const xhr = new XMLHttpRequest();
    __tsbActiveXhr = xhr;
    xhr.open('POST', '/api/channel-browser/upload', true);
    xhr.upload.onprogress = (ev) => {
      if (ev.lengthComputable && ev.total > 0) {
        nextItem.stagedBytes = ev.loaded;
        nextItem.stagePct = Math.min(99, Math.round((ev.loaded / ev.total) * 100));
        refreshUnifiedUploadUI();
      }
    };
    xhr.onload = () => {
      __tsbActiveXhr = null;
      __tsbPumpBusy = false;
      if (nextItem.status === 'cancelled') { pumpLocalUploadQueue(); return; }
      try {
        const res = JSON.parse(xhr.responseText || '{}');
        if (xhr.status >= 200 && xhr.status < 300 && res.ok && res.job) {
          nextItem.serverJobId = res.job.id;
          nextItem.status = 'uploading';
          nextItem.uploadPct = 0;
          if (res.queue) handleBackendUploadSync(res.queue);
          else refreshUnifiedUploadUI();
          return;
        }
        nextItem.status = 'failed';
        showTgToast('Upload failed: ' + (res.error || `HTTP ${xhr.status}`));
      } catch (_) {
        nextItem.status = 'failed';
        showTgToast('Upload failed: invalid server response');
      }
      refreshUnifiedUploadUI();
      pumpLocalUploadQueue();
    };
    xhr.onerror = xhr.onabort = () => {
      __tsbActiveXhr = null;
      __tsbPumpBusy = false;
      if (nextItem.status !== 'cancelled') nextItem.status = 'failed';
      refreshUnifiedUploadUI();
      pumpLocalUploadQueue();
    };
    xhr.send(fd);
    setTimeout(pumpLocalUploadQueue, 60);
  }

  window.__tsbEnqueueLocalUploads = function(filesArr, opts) {
    const arr = Array.from(filesArr || []).filter(Boolean);
    if (!arr.length) return;
    arr.forEach((file) => {
      __tsbLocalSeq += 1;
      const entry = {
        clientId: 'loc_up_' + Date.now() + '_' + __tsbLocalSeq,
        file,
        chatId: Number(opts.chatId || 0),
        replyToId: Number(opts.replyToId || 0),
        groupId: opts.groupId || '',
        groupIndex: Number(opts.groupIndex || 0),
        groupTotal: Number(opts.groupTotal || 0),
        sendMode: opts.sendMode || 'document',
        caption: opts.caption || '',
        isComment: !!opts.isComment,
        status: 'queued',
        stagePct: 0,
        stagedBytes: 0,
        uploadPct: 0,
        uploadedBytes: 0,
        serverJobId: null,
        meta: { width: 0, height: 0, duration: 0, thumbUrl: '', kind: 'document' }
      };
      // Append at bottom of FIFO queue (preserves exact order when adding files mid-mass-upload!)
      window.__tsbLocalUploadQueue.push(entry);
      // Rapid parallel metadata scan -> updates optimistic row & queue instantaneously
      scanLocalFileMetadata(file).then((m) => {
        entry.meta = m;
        refreshUnifiedUploadUI();
      });
    });
    // Instantaneous hot-update in message list & Upload Queue!
    refreshUnifiedUploadUI();
    const feed = document.getElementById('channel-items');
    if (feed) feed.scrollTop = feed.scrollHeight;
    // Start single-active-file pump (only stages head file if backend is idle)
    pumpLocalUploadQueue();
  };

  // Re-attach optimistic rows automatically after any feed re-render
  const __origApplyRender = typeof applyLiveFilterSortAndRender === 'function' ? applyLiveFilterSortAndRender : null;
  if (__origApplyRender) {
    const _wrappedFeedObs = setInterval(() => {
      if ((window.__tsbLocalUploadQueue || []).some(x => x.status === 'queued' || x.status === 'staging' || x.status === 'uploading')) {
        const feed = document.getElementById('channel-items');
        if (feed && !feed.querySelector('.tg-msg-row.tsb-optimistic')) {
          renderOptimisticUploadRows();
        }
      }
    }, 400);
  }

  // Override pollUploadQueue to merge with local FIFO queue seamlessly
  const __origPollUploadQueue = pollUploadQueue;
  pollUploadQueue = async function() {
    try {
      const r = await _origFetch('/api/channel-browser/uploads');
      if (r.ok) handleBackendUploadSync(await r.json());
    } catch (_) {}
  };

  // =========================================================================
  // 21. v4.20.0 1:1 Telegram WYSIWYG Rich Text Composer + Floating Toolbar
  //     + Exact UTF-16 TDLib Entities + Bidirectional Draft/Reply Sync
  // =========================================================================
  const FMT_CSS = `
    .tsb-wysiwyg-input {
      flex: 1 1 auto !important;
      width: auto !important;
      min-width: 0 !important;
      min-height: 44px;
      max-height: 180px;
      overflow-y: auto;
      padding: 10px 14px;
      border-radius: 12px;
      background: #0d1629;
      border: 1px solid #24385c;
      color: #edf2f7;
      font-size: 13.5px;
      line-height: 1.48;
      outline: none;
      white-space: pre-wrap;
      word-break: break-word;
      cursor: text;
    }
    .tsb-wysiwyg-input:focus { border-color: #38bdf8; box-shadow: 0 0 0 2px rgba(56,189,248,0.16); }
    .tsb-wysiwyg-input:empty::before {
      content: attr(data-placeholder);
      color: #64748b;
      pointer-events: none;
    }
    .tsb-wysiwyg-input strong, .tsb-wysiwyg-input b { font-weight: 800; color: #ffffff; }
    .tsb-wysiwyg-input em, .tsb-wysiwyg-input i { font-style: italic; }
    .tsb-wysiwyg-input u { text-decoration: underline; text-underline-offset: 2px; }
    .tsb-wysiwyg-input s, .tsb-wysiwyg-input strike, .tsb-wysiwyg-input del { text-decoration: line-through; opacity: 0.85; }
    .tsb-wysiwyg-input code.tg-code { font-family: Consolas, ui-monospace, monospace; background: #1e293b; color: #7dd3fc; padding: 1px 5px; border-radius: 4px; font-size: 12.5px; }
    .tsb-wysiwyg-input .tg-spoiler-edit { background: rgba(148,163,184,0.22); border-bottom: 1px dotted #94a3b8; border-radius: 4px; padding: 0 3px; }
    .tsb-wysiwyg-input blockquote.tg-quote { margin: 4px 0; padding: 3px 10px; border-left: 3px solid #38bdf8; background: rgba(56,189,248,0.08); border-radius: 0 6px 6px 0; color: #cbd5e1; }
    .tsb-wysiwyg-input a.tg-link { color: #60a5fa; text-decoration: underline; }
    #tsb-fmt-toolbar {
      position: fixed; z-index: 10050; display: none; align-items: center; gap: 3px;
      background: #0f172a; border: 1px solid #334155; border-radius: 10px; padding: 4px 6px;
      box-shadow: 0 12px 30px rgba(0,0,0,0.62); backdrop-filter: blur(8px);
    }
    #tsb-fmt-toolbar.open { display: flex; }
    #tsb-fmt-toolbar button {
      background: transparent; border: none; color: #e2e8f0; border-radius: 6px;
      padding: 4px 8px; font-size: 12.5px; font-weight: 700; cursor: pointer;
    }
    #tsb-fmt-toolbar button:hover { background: #1e293b; color: #38bdf8; }
  `;
  if (!document.getElementById('tsb-fmt-css')) {
    const st = document.createElement('style');
    st.id = 'tsb-fmt-css';
    st.textContent = FMT_CSS;
    document.head.appendChild(st);
  }

  function isWysiwygEl(el) {
    return !!(el && el.isContentEditable && el.id === 'channel-compose-input');
  }
  function isFmtComposer(el) {
    if (!el) return false;
    if (isWysiwygEl(el)) return true;
    return el.tagName === 'TEXTAREA' && (
      el.id === 'tsb-inpane-input' || el.id === 'tsb-upload-caption'
    );
  }

  function getEditorPlainText(el) {
    if (!el) return '';
    if (!el.isContentEditable) return el.value || '';
    let out = '';
    const walk = (node) => {
      if (node.nodeType === 3) {
        out += node.nodeValue || '';
        return;
      }
      if (node.nodeType !== 1) return;
      const tag = node.tagName;
      if (tag === 'BR') { out += '\n'; return; }
      const isBlock = (tag === 'DIV' || tag === 'P' || tag === 'BLOCKQUOTE');
      if (isBlock && out.length > 0 && !out.endsWith('\n')) out += '\n';
      for (const ch of node.childNodes) walk(ch);
      if (isBlock && out.length > 0 && !out.endsWith('\n') && node.nextSibling) out += '\n';
    };
    for (const ch of el.childNodes) walk(ch);
    return out.replace(/\u00a0/g, ' ');
  }

  function serializeComposerToFormattedText(el) {
    if (!el) return { text: '', entities: [] };
    if (!el.isContentEditable) return { text: el.value || '', entities: [] };
    let plain = '';
    const ents = [];
    const activeStarts = [];

    const pushFmt = (type, extra) => {
      activeStarts.push({ type, offset: plain.length, extra: extra || {} });
    };
    const popFmt = (idx) => {
      const st = activeStarts.splice(idx, 1)[0];
      const len = plain.length - st.offset;
      if (len > 0) {
        const ej = { offset: st.offset, length: len, type: st.type };
        if (st.extra.url) ej.url = st.extra.url;
        if (st.extra.language) ej.language = st.extra.language;
        ents.push(ej);
      }
    };

    const walk = (node) => {
      if (node.nodeType === 3) {
        plain += (node.nodeValue || '').replace(/\u00a0/g, ' ');
        return;
      }
      if (node.nodeType !== 1) return;
      const tag = node.tagName;
      if (tag === 'BR') {
        plain += '\n';
        return;
      }
      const isBlock = (tag === 'DIV' || tag === 'P' || tag === 'BLOCKQUOTE');
      if (isBlock && plain.length > 0 && !plain.endsWith('\n')) plain += '\n';

      const pushed = [];
      const add = (t, ex) => { pushFmt(t, ex); pushed.push(activeStarts.length - 1); };
      if (tag === 'STRONG' || tag === 'B') add('textEntityTypeBold');
      else if (tag === 'EM' || tag === 'I') add('textEntityTypeItalic');
      else if (tag === 'U') add('textEntityTypeUnderline');
      else if (tag === 'S' || tag === 'STRIKE' || tag === 'DEL') add('textEntityTypeStrikethrough');
      else if (tag === 'CODE') add('textEntityTypeCode');
      else if (tag === 'PRE') add('textEntityTypePre');
      else if (tag === 'BLOCKQUOTE') add('textEntityTypeBlockQuote');
      else if (tag === 'A' && node.getAttribute('href')) add('textEntityTypeTextUrl', { url: node.getAttribute('href') });
      else if (node.classList && (node.classList.contains('tg-spoiler-edit') || node.dataset?.fmt === 'spoiler')) add('textEntityTypeSpoiler');

      for (const ch of node.childNodes) walk(ch);

      for (let k = 0; k < pushed.length; k++) {
        popFmt(activeStarts.length - 1);
      }
      if (isBlock && plain.length > 0 && !plain.endsWith('\n') && node.nextSibling) plain += '\n';
    };

    for (const ch of el.childNodes) walk(ch);
    return { text: plain, entities: ents };
  }
  window.__tsbSerializeComposer = serializeComposerToFormattedText;

  function renderFormattedTextToEditor(el, text, entities) {
    if (!el) return;
    document.getElementById('tsb-fmt-toolbar')?.classList.remove('open');
    if (!el.isContentEditable) {
      el.value = text || '';
      return;
    }
    const raw = text || '';
    if (!raw) {
      el.innerHTML = '';
      return;
    }
    const html = formatTelegramText(raw, Array.isArray(entities) ? entities : [])
      .replace(/class="tg-spoiler"/g, 'class="tg-spoiler-edit" data-fmt="spoiler"');
    el.innerHTML = html;
  }
  window.__tsbRenderFormattedToEditor = renderFormattedTextToEditor;
  window.__tsbFormatTelegramText = formatTelegramText;

  function setCaretAtOffset(el, start, end) {
    const sel = window.getSelection();
    if (!sel) return;
    const range = document.createRange();
    let pos = 0, sNode = null, sOff = 0, eNode = null, eOff = 0;
    const find = (node) => {
      if (node.nodeType === 3) {
        const len = node.nodeValue.length;
        if (!sNode && pos + len >= start) { sNode = node; sOff = start - pos; }
        if (!eNode && pos + len >= end) { eNode = node; eOff = end - pos; }
        pos += len;
      } else if (node.nodeType === 1) {
        if (node.tagName === 'BR') pos += 1;
        else for (const c of node.childNodes) { if (eNode) break; find(c); }
      }
    };
    find(el);
    if (sNode) {
      range.setStart(sNode, Math.max(0, sOff));
      if (eNode) range.setEnd(eNode, Math.max(0, eOff));
      else range.collapse(true);
      sel.removeAllRanges();
      sel.addRange(range);
    }
  }

  function upgradeComposerToWysiwyg() {
    const oldEl = document.getElementById('channel-compose-input');
    if (!oldEl || oldEl.isContentEditable) return;
    const div = document.createElement('div');
    div.id = 'channel-compose-input';
    div.className = 'search-input tsb-wysiwyg-input';
    div.contentEditable = 'true';
    div.setAttribute('role', 'textbox');
    div.setAttribute('aria-multiline', 'true');
    div.setAttribute('data-placeholder', oldEl.getAttribute('placeholder') || 'Write a message...');

    Object.defineProperty(div, 'value', {
      get() { return getEditorPlainText(div); },
      set(v) {
        const s = (v == null) ? '' : String(v);
        if (!s) div.innerHTML = '';
        else div.textContent = s;
      },
      configurable: true
    });
    div.setSelectionRange = function(start, end) {
      setCaretAtOffset(div, Number(start || 0), Number(end == null ? start : end));
    };

    oldEl.parentNode.replaceChild(div, oldEl);

    // v4.45.0 Bug 4 Fix: Parse Telegram Desktop rich-text HTML clipboard (bold, italic, underline, strike, code, pre, spoiler, quote, links)
    function sanitizeTelegramClipboardHtml(rawHtml) {
      if (!rawHtml || typeof rawHtml !== 'string') return '';
      const doc = new DOMParser().parseFromString(rawHtml, 'text/html');
      const out = document.createDocumentFragment();
      const hasRichTag = (root) => !!root.querySelector('b,strong,i,em,u,s,strike,del,code,pre,blockquote,a[href],tg-spoiler,[class*="spoiler"],[style*="font-weight"],[style*="font-style"],[style*="text-decoration"]');
      if (!hasRichTag(doc.body)) return '';

      const convert = (node) => {
        if (node.nodeType === 3) return document.createTextNode(node.nodeValue || '');
        if (node.nodeType !== 1) return null;
        const tag = node.tagName.toUpperCase();
        if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'META' || tag === 'LINK') return null;
        if (tag === 'BR') return document.createElement('br');

        const inner = document.createDocumentFragment();
        for (const ch of node.childNodes) {
          const c = convert(ch);
          if (c) inner.appendChild(c);
        }

        const st = (node.getAttribute('style') || '').toLowerCase();
        const cls = (node.className && typeof node.className === 'string') ? node.className.toLowerCase() : '';
        const isSpoiler = tag === 'TG-SPOILER' || cls.includes('spoiler') || node.dataset?.fmt === 'spoiler';
        const wrappers = [];
        if (tag === 'A' && node.getAttribute('href')) {
          const href = node.getAttribute('href').trim();
          if (/^(https?:\/\/|tg:\/\/|mailto:)/i.test(href)) {
            const a = document.createElement('a');
            a.href = href; a.target = '_blank'; a.rel = 'noopener noreferrer';
            wrappers.push(a);
          }
        }
        if (tag === 'BLOCKQUOTE') wrappers.push(document.createElement('blockquote'));
        if (tag === 'PRE') wrappers.push(document.createElement('pre'));
        if (tag === 'CODE') wrappers.push(document.createElement('code'));
        if (isSpoiler) {
          const sp = document.createElement('span');
          sp.className = 'tg-spoiler-edit';
          sp.dataset.fmt = 'spoiler';
          wrappers.push(sp);
        }
        if (tag === 'B' || tag === 'STRONG' || /font-weight\s*:\s*(bold|[6-9]00)/.test(st)) wrappers.push(document.createElement('b'));
        if (tag === 'I' || tag === 'EM' || /font-style\s*:\s*italic/.test(st)) wrappers.push(document.createElement('i'));
        if (tag === 'U' || /text-decoration[^;]*underline/.test(st)) wrappers.push(document.createElement('u'));
        if (tag === 'S' || tag === 'STRIKE' || tag === 'DEL' || /text-decoration[^;]*line-through/.test(st)) wrappers.push(document.createElement('s'));

        if (wrappers.length) {
          let cur = inner;
          for (let wi = wrappers.length - 1; wi >= 0; wi--) {
            wrappers[wi].appendChild(cur);
            cur = wrappers[wi];
          }
          return cur;
        }
        if ((tag === 'P' || tag === 'DIV') && node.nextSibling) {
          inner.appendChild(document.createElement('br'));
        }
        return inner;
      };

      for (const ch of doc.body.childNodes) {
        const c = convert(ch);
        if (c) out.appendChild(c);
      }
      const tmp = document.createElement('div');
      tmp.appendChild(out);
      // Issue #10: Strip boundary <br> and leading/trailing newlines introduced by HTML clipboard wrappers
      return tmp.innerHTML.replace(/^(?:<br\s*\/?>|\r|\n)+|(?:<br\s*\/?>|\r|\n)+$/gi, '');
    }

    // Issue #10: Scoped copy sanitizer for manual selection inside message bubbles (prevents top/bottom blank lines)
    if (!window.__tsbCopySanitizerBound) {
      window.__tsbCopySanitizerBound = true;
      document.addEventListener('copy', (ev) => {
        const sel = window.getSelection();
        if (!sel || sel.isCollapsed || !sel.rangeCount) return;
        const anc = sel.anchorNode && (sel.anchorNode.nodeType === 1 ? sel.anchorNode : sel.anchorNode.parentElement);
        if (!anc || !anc.closest || !anc.closest('.tg-msg-bubble, .tg-msg-text, .tg-album-caption, #channel-items-list')) return;
        const plain = sel.toString().replace(/^(?:\r?\n)+|(?:\r?\n)+$/g, '');
        if (ev.clipboardData) {
          ev.preventDefault();
          ev.clipboardData.setData('text/plain', plain);
          const frag = sel.getRangeAt(0).cloneContents();
          const wrap = document.createElement('div');
          wrap.appendChild(frag);
          const cleanH = wrap.innerHTML.replace(/^(?:<br\s*\/?>|\r|\n)+|(?:<br\s*\/?>|\r|\n)+$/gi, '');
          if (cleanH) ev.clipboardData.setData('text/html', cleanH);
        }
      });
    }

    div.addEventListener('paste', (e) => {
      e.preventDefault();
      const cd = e.clipboardData || window.clipboardData;
      const html = cd?.getData('text/html') || '';
      const cleanHtml = sanitizeTelegramClipboardHtml(html);
      if (cleanHtml) {
        const sel = window.getSelection();
        if (sel && sel.rangeCount > 0) {
          const range = sel.getRangeAt(0);
          range.deleteContents();
          const holder = document.createElement('div');
          holder.innerHTML = cleanHtml;
          const frag = document.createDocumentFragment();
          let lastNode = null;
          while (holder.firstChild) {
            lastNode = holder.firstChild;
            frag.appendChild(lastNode);
          }
          range.insertNode(frag);
          if (lastNode) {
            range.setStartAfter(lastNode);
            range.collapse(true);
            sel.removeAllRanges();
            sel.addRange(range);
          }
        } else {
          div.innerHTML += cleanHtml;
        }
        div.dispatchEvent(new Event('input', { bubbles: true }));
        return;
      }
      const txt = cd?.getData('text/plain') || '';
      document.execCommand('insertText', false, txt);
    });

    div.addEventListener('keydown', (e) => {
      if ((e.ctrlKey || e.metaKey) && !e.altKey && (e.key === 'a' || e.key === 'A')) {
        e.preventDefault();
        e.stopImmediatePropagation();
        const range = document.createRange();
        range.selectNodeContents(div);
        const sel = window.getSelection();
        if (sel) { sel.removeAllRanges(); sel.addRange(range); }
        return;
      }
      if (e.key === 'Enter' && !e.shiftKey && !e.ctrlKey && !e.metaKey && !e.altKey) {
        if (__tsbMainComposeMode.mode !== 'none') return;
        e.preventDefault();
        // v4.45.0 Bug 5 Fix: Stop app.js's duplicate keydown Enter listener on the same element from also calling channelSubmitCompose()!
        e.stopImmediatePropagation();
        e.stopPropagation();
        const sendBtn = document.getElementById('channel-compose-submit') || div.closest('.telegram-composer')?.querySelector('button[type="submit"], button:last-of-type');
        if (sendBtn) sendBtn.click();
      }
    });

    div.addEventListener('input', () => {
      __tsbLastLocalEditTs = Date.now();
      scheduleDraftSync(false);
    });
  }

  upgradeComposerToWysiwyg();
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', upgradeComposerToWysiwyg);

  const __tsbBaseFetch2 = window.fetch;
  let __tsbLastSendSig = '';
  let __tsbLastSendTs = 0;
  window.fetch = async function(input, init) {
    try {
      const url = typeof input === 'string' ? input : (input && input.url) || '';
      if (init && init.method === 'POST' && typeof init.body === 'string' &&
          (url.includes('/api/channel-browser/send') || url.includes('/api/channel-browser/reply') ||
           url.includes('/api/channel-browser/edit') || url.includes('/api/channel-browser/comment'))) {
        if (url.includes('/api/channel-browser/send') || url.includes('/api/channel-browser/reply')) {
          const sig = url + '|' + init.body;
          const nowTs = Date.now();
          if (sig === __tsbLastSendSig && (nowTs - __tsbLastSendTs) < 600) {
            return new Response(JSON.stringify({ ok: true, deduplicated: true }), {
              status: 200,
              headers: { 'Content-Type': 'application/json' },
            });
          }
          __tsbLastSendSig = sig;
          __tsbLastSendTs = nowTs;
        }
        const b = JSON.parse(init.body);
        if (!Array.isArray(b.entities) || !b.entities.length) {
          const inp = document.getElementById('channel-compose-input');
          if (inp && inp.isContentEditable) {
            const ft = serializeComposerToFormattedText(inp);
            if (ft.text.trim() === (b.text || '').trim() && ft.entities.length) {
              b.text = ft.text.trim();
              b.entities = ft.entities;
              init = Object.assign({}, init, { body: JSON.stringify(b) });
            }
          }
        }
        if (url.includes('/api/channel-browser/send') || url.includes('/api/channel-browser/reply')) {
          setTimeout(() => scheduleDraftSync(true, 0, '', []), 50);
          // v4.47.0 Bug 2 Fix: Always pin & scroll all the way to the bottom when sending a message,
          // even if user was jumped to an older message via reply-quote!
          const wasInHistory = !!__tsbInHistoryWindow;
          __tsbAtBottomPinned = true;
          __tsbJumpLockUntil = 0;
          __tsbInHistoryWindow = false;
          const feedEl = document.getElementById('channel-items');
          if (feedEl) feedEl.dataset.tsbUserScrolledUp = '';
          document.getElementById('tsb-scroll-bottom-btn')?.classList.remove('visible');
          const respPromise = __tsbBaseFetch2.call(this, input, init);
          respPromise.then(() => {
            const snapBottom = () => {
              const f = document.getElementById('channel-items');
              if (f && __tsbAtBottomPinned) f.scrollTop = f.scrollHeight;
            };
            if (wasInHistory) {
              document.getElementById('channel-refresh-btn')?.click();
            }
            snapBottom();
            requestAnimationFrame(snapBottom);
            setTimeout(snapBottom, 180);
            setTimeout(snapBottom, 450);
          }).catch(() => {});
          return respPromise;
        }
      }
    } catch (_) {}
    return __tsbBaseFetch2.call(this, input, init);
  };

  function ensureFmtToolbar() {
    let tb = document.getElementById('tsb-fmt-toolbar');
    if (tb) return tb;
    tb = document.createElement('div');
    tb.id = 'tsb-fmt-toolbar';
    tb.innerHTML = `
      <button type="button" data-fmt="bold" title="Bold (Ctrl+B)">B</button>
      <button type="button" data-fmt="italic" title="Italic (Ctrl+I)"><i>I</i></button>
      <button type="button" data-fmt="underline" title="Underline (Ctrl+U)"><u>U</u></button>
      <button type="button" data-fmt="strike" title="Strikethrough (Ctrl+Shift+X)"><s>S</s></button>
      <button type="button" data-fmt="code" title="Monospace (Ctrl+Shift+M)">&lt;/&gt;</button>
      <button type="button" data-fmt="spoiler" title="Spoiler (Ctrl+Shift+P)">||</button>
      <button type="button" data-fmt="quote" title="Quote">&ldquo;</button>
      <button type="button" data-fmt="link" title="Link (Ctrl+K)">🔗</button>
      <button type="button" data-fmt="clear" title="Clear formatting (Ctrl+Shift+N)">Tx</button>
    `;
    document.body.appendChild(tb);
    tb.addEventListener('mousedown', (e) => {
      e.preventDefault();
      const btn = e.target.closest('button[data-fmt]');
      if (!btn || !window.__tsbFmtTarget) return;
      applyTelegramFormat(window.__tsbFmtTarget, btn.dataset.fmt);
      tb.classList.remove('open');
    });
    return tb;
  }

  function wrapWysiwygSelection(el, fmt) {
    el.focus();
    const sel = window.getSelection();
    if (!sel || sel.rangeCount === 0) return;
    const range = sel.getRangeAt(0);
    if (!el.contains(range.commonAncestorContainer)) return;

    if (fmt === 'bold') { document.execCommand('bold', false); return; }
    if (fmt === 'italic') { document.execCommand('italic', false); return; }
    if (fmt === 'underline') { document.execCommand('underline', false); return; }
    if (fmt === 'strike') { document.execCommand('strikeThrough', false); return; }
    if (fmt === 'clear') {
      document.execCommand('removeFormat', false);
      if (!range.collapsed) {
        const txt = range.toString();
        range.deleteContents();
        range.insertNode(document.createTextNode(txt));
      }
      return;
    }

    const txt = range.toString();
    if (!txt) return;
    let node = null;
    if (fmt === 'code') {
      node = document.createElement('code');
      node.className = 'tg-code';
      node.textContent = txt;
    } else if (fmt === 'spoiler') {
      node = document.createElement('span');
      node.className = 'tg-spoiler-edit';
      node.dataset.fmt = 'spoiler';
      node.textContent = txt;
    } else if (fmt === 'quote') {
      node = document.createElement('blockquote');
      node.className = 'tg-quote';
      node.textContent = txt;
    } else if (fmt === 'link') {
      const url = window.prompt('Enter URL (https://...):', 'https://');
      if (!url) return;
      node = document.createElement('a');
      node.className = 'tg-link';
      node.href = url.trim();
      node.textContent = txt;
    }
    if (node) {
      range.deleteContents();
      range.insertNode(node);
      const nr = document.createRange();
      nr.selectNodeContents(node);
      sel.removeAllRanges();
      sel.addRange(nr);
    }
  }

  function applyTelegramFormat(el, fmt) {
    if (!el) return;
    if (isWysiwygEl(el)) {
      wrapWysiwygSelection(el, fmt);
      el.dispatchEvent(new Event('input', { bubbles: true }));
      return;
    }
    const s = el.selectionStart || 0, e = el.selectionEnd || 0;
    const val = el.value || '';
    const selTxt = val.slice(s, e);
    const wrap = (l, r) => selTxt ? (l + selTxt + r) : (l + r);
    let rep = selTxt;
    if (fmt === 'bold') rep = wrap('**', '**');
    else if (fmt === 'italic') rep = wrap('__', '__');
    else if (fmt === 'underline') rep = wrap('<u>', '</u>');
    else if (fmt === 'strike') rep = wrap('~~', '~~');
    else if (fmt === 'code') rep = selTxt.includes('\n') ? wrap('```\n', '\n```') : wrap('`', '`');
    else if (fmt === 'spoiler') rep = wrap('||', '||');
    else if (fmt === 'quote') rep = (selTxt || 'quote').split('\n').map(line => line.startsWith('> ') ? line : ('> ' + line)).join('\n');
    else if (fmt === 'link') {
      const url = window.prompt('Enter URL (https://...):', 'https://');
      if (!url) return;
      rep = `[${selTxt || 'link'}](${url.trim()})`;
    } else if (fmt === 'clear') {
      rep = selTxt.replace(/\*\*|__|~~|\|\||`|<u>|<\/u>/g, '').replace(/^>\s+/gm, '');
    }
    el.value = val.slice(0, s) + rep + val.slice(e);
    el.selectionStart = s;
    el.selectionEnd = s + rep.length;
    el.dispatchEvent(new Event('input', { bubbles: true }));
    el.focus();
  }

  document.addEventListener('keydown', (e) => {
    const ta = isFmtComposer(e.target) ? e.target : document.activeElement;
    if (!isFmtComposer(ta)) return;
    const mod = e.ctrlKey || e.metaKey;
    if (!mod) return;
    const k = (e.key || '').toLowerCase();
    if (!e.shiftKey && k === 'b') { e.preventDefault(); applyTelegramFormat(ta, 'bold'); }
    else if (!e.shiftKey && k === 'i') { e.preventDefault(); applyTelegramFormat(ta, 'italic'); }
    else if (!e.shiftKey && k === 'u') { e.preventDefault(); applyTelegramFormat(ta, 'underline'); }
    else if (!e.shiftKey && k === 'k') { e.preventDefault(); applyTelegramFormat(ta, 'link'); }
    else if (e.shiftKey && k === 'x') { e.preventDefault(); applyTelegramFormat(ta, 'strike'); }
    else if (e.shiftKey && k === 'm') { e.preventDefault(); applyTelegramFormat(ta, 'code'); }
    else if (e.shiftKey && k === 'p') { e.preventDefault(); applyTelegramFormat(ta, 'spoiler'); }
    else if (e.shiftKey && k === 'n') { e.preventDefault(); applyTelegramFormat(ta, 'clear'); }
  }, true);

  function hasActiveSelection(el) {
    if (!el) return false;
    if (isWysiwygEl(el)) {
      const sel = window.getSelection();
      return !!(sel && sel.rangeCount > 0 && !sel.getRangeAt(0).collapsed && el.contains(sel.getRangeAt(0).commonAncestorContainer));
    }
    return el.selectionStart !== el.selectionEnd;
  }

  function updateFmtToolbarPos(ta) {
    const tb = ensureFmtToolbar();
    if (!isFmtComposer(ta) || !hasActiveSelection(ta)) {
      tb.classList.remove('open');
      return;
    }
    window.__tsbFmtTarget = ta;
    const r = ta.getBoundingClientRect();
    tb.classList.add('open');
    const tr = tb.getBoundingClientRect();
    const top = Math.max(8, r.top - tr.height - 8);
    const left = Math.max(8, Math.min(window.innerWidth - tr.width - 8, r.left + 12));
    tb.style.top = top + 'px';
    tb.style.left = left + 'px';
  }

  document.addEventListener('mouseup', (e) => {
    const comp = e.target?.closest?.('#channel-compose-input, #tsb-inpane-input, #tsb-upload-caption');
    if (isFmtComposer(comp)) setTimeout(() => updateFmtToolbarPos(comp), 10);
    else if (!e.target.closest?.('#tsb-fmt-toolbar')) document.getElementById('tsb-fmt-toolbar')?.classList.remove('open');
  });
  document.addEventListener('keyup', (e) => {
    const comp = e.target?.closest?.('#channel-compose-input, #tsb-inpane-input, #tsb-upload-caption');
    if (isFmtComposer(comp)) updateFmtToolbarPos(comp);
  });

  // =========================================================================
  // 22. v4.20.0 Bidirectional TDLib Draft & Reply Sync (PC <-> Phone)
  // =========================================================================
  let __tsbDraftTimer = null;
  let __tsbLastLocalEditTs = 0;
  let __tsbLastLoadedDraftChat = 0;

  function getActiveChatId() {
    const sel = document.getElementById('channel-select');
    return sel ? Number(sel.value || 0) : 0;
  }

  function scheduleDraftSync(immediate, forcedReply, forcedText, forcedEnts) {
    clearTimeout(__tsbDraftTimer);
    const run = () => {
      const chatId = getActiveChatId();
      if (!chatId) return;
      if (__tsbMainComposeMode.mode === 'edit') return;
      const inp = document.getElementById('channel-compose-input');
      const ft = (forcedText !== undefined)
        ? { text: forcedText, entities: forcedEnts || [] }
        : serializeComposerToFormattedText(inp);
      const replyId = (forcedReply !== undefined)
        ? Number(forcedReply || 0)
        : (__tsbMainComposeMode.mode === 'reply' && __tsbMainComposeMode.item ? Number(__tsbMainComposeMode.item.message_id || 0) : 0);
      _origFetch('/api/channel-browser/draft', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ chat_id: chatId, reply_to_message_id: replyId, text: ft.text, entities: ft.entities })
      }).catch(() => {});
    };
    if (immediate) run();
    else __tsbDraftTimer = setTimeout(run, 380);
  }
  window.__tsbScheduleDraftSync = scheduleDraftSync;

  window.__tsbResetDraftEditCooldown = () => { __tsbLastLocalEditTs = 0; };
  window.__tsbApplySyncedDraft = function(draft, fromRemote) {
    if (!draft) return;
    if (fromRemote && Date.now() - __tsbLastLocalEditTs < 700) return;
    const inp = document.getElementById('channel-compose-input');
    if (inp && __tsbMainComposeMode.mode !== 'edit') {
      renderFormattedTextToEditor(inp, draft.text || '', draft.entities || []);
    }
    const rmid = Number(draft.reply_to_message_id || 0);
    if (rmid > 0) {
      const target = (typeof rawItems !== 'undefined' && Array.isArray(rawItems) ? rawItems.find(x => Number(x.message_id) === rmid) : null) || {
        chat_id: getActiveChatId(),
        message_id: rmid,
        sender_name: getActiveChannelTitle() || '',
        text: ''
      };
      const res = ensureMainComposeContextBar();
      if (res && res.bar) {
        __tsbMainComposeMode = { mode: 'reply', item: target };
        res.bar.classList.remove('mode-edit');
        res.bar.querySelector('#tsb-mcb-title').textContent = `Reply to ${target.sender_name || getActiveChannelTitle() || ('#' + rmid)} (#${rmid})`;
        res.bar.querySelector('#tsb-mcb-prev').textContent = target.text || target.caption || target.file_name || '';
        res.bar.classList.add('open');
      }
    } else if (__tsbMainComposeMode.mode === 'reply') {
      clearMainComposeMode(true);
    }
  };

  async function loadDraftForActiveChannel() {
    const chatId = getActiveChatId();
    if (!chatId || chatId === __tsbLastLoadedDraftChat) return;
    __tsbLastLoadedDraftChat = chatId;
    try {
      const r = await _origFetch('/api/channel-browser/draft?chat_id=' + encodeURIComponent(chatId));
      if (r.ok) {
        const d = await r.json();
        window.__tsbApplySyncedDraft(d, false);
      }
    } catch (_) {}
  }

  document.getElementById('channel-select')?.addEventListener('change', () => {
    __tsbLastLoadedDraftChat = 0;
    setTimeout(loadDraftForActiveChannel, 120);
  });
  setTimeout(loadDraftForActiveChannel, 1200);

  // =========================================================================
  // 23. v4.21.0 1:1 Telegram SendFilesBox Modal (Image 1) + Zero-Copy Native
  //     Win32 WebView2 Instant Upload (0 B Disk Staging)
  // =========================================================================
  const V421_CSS = `
    :root {
      --tsb-accent: #e11d48;
      --tsb-chat-bg: none;
    }
    /* 1:1 Telegram SendFilesBox Modal (Image 1 in TSB Dark Navy) */
    #tsb-sfb-backdrop {
      position: fixed; inset: 0; z-index: 10040; display: none;
      align-items: center; justify-content: center;
      background: rgba(5, 10, 22, 0.72); backdrop-filter: blur(5px);
    }
    #tsb-sfb-backdrop.open { display: flex; }
    #tsb-sfb-modal {
      width: 410px; max-width: 94vw; max-height: 86vh;
      display: flex; flex-direction: column;
      background: #0f172a; border: 1px solid #26395c; border-radius: 14px;
      box-shadow: 0 22px 60px rgba(0,0,0,0.68); color: #eef4ff; overflow: hidden;
      font-family: inherit;
    }
    .tsb-sfb-hdr {
      display: flex; align-items: center; justify-content: space-between;
      padding: 16px 18px 12px 20px; font-size: 16px; font-weight: 700; color: #f8fafc;
    }
    .tsb-sfb-icon-btn {
      background: transparent; border: none; color: #8ea6cb; cursor: pointer;
      width: 30px; height: 30px; border-radius: 50%; display: inline-flex;
      align-items: center; justify-content: center; font-size: 16px;
    }
    .tsb-sfb-icon-btn:hover { background: rgba(148,163,184,0.14); color: #fff; }
    #tsb-sfb-list {
      flex: 1 1 auto; overflow-y: auto; max-height: 360px; padding: 4px 10px 8px 14px;
      display: flex; flex-direction: column; gap: 4px;
    }
    /* v4.33.0 Point 1 Fix: Signature Colorful Neon Cyan-Violet-Crimson Scrollbar across Send File Box & ALL TSB Modals/Panels */
    #tsb-sfb-list,
    #tsb-sfb-caption,
    .tsb-uq-body,
    .tsb-uq-group-items,
    .tsb-tg-chat-list,
    .tsb-tg-special-body,
    .tsb-tg-feed,
    .tsb-tg-drawer-body {
      scrollbar-width: thin !important;
      scrollbar-color: #ff4d88 rgba(8, 19, 41, 0.88) !important;
    }
    #tsb-sfb-list::-webkit-scrollbar,
    #tsb-sfb-caption::-webkit-scrollbar,
    .tsb-uq-body::-webkit-scrollbar,
    .tsb-uq-group-items::-webkit-scrollbar,
    .tsb-tg-chat-list::-webkit-scrollbar,
    .tsb-tg-special-body::-webkit-scrollbar,
    .tsb-tg-feed::-webkit-scrollbar,
    .tsb-tg-drawer-body::-webkit-scrollbar {
      width: 10px !important;
      height: 10px !important;
    }
    #tsb-sfb-list::-webkit-scrollbar-track,
    #tsb-sfb-caption::-webkit-scrollbar-track,
    .tsb-uq-body::-webkit-scrollbar-track,
    .tsb-uq-group-items::-webkit-scrollbar-track,
    .tsb-tg-chat-list::-webkit-scrollbar-track,
    .tsb-tg-special-body::-webkit-scrollbar-track,
    .tsb-tg-feed::-webkit-scrollbar-track,
    .tsb-tg-drawer-body::-webkit-scrollbar-track {
      margin-block: 6px;
      border-radius: 999px !important;
      background: linear-gradient(180deg, rgba(17, 41, 78, 0.94) 0%, rgba(8, 19, 41, 0.96) 100%) !important;
      border: 1px solid rgba(74, 112, 178, 0.42) !important;
    }
    #tsb-sfb-list::-webkit-scrollbar-thumb,
    #tsb-sfb-caption::-webkit-scrollbar-thumb,
    .tsb-uq-body::-webkit-scrollbar-thumb,
    .tsb-uq-group-items::-webkit-scrollbar-thumb,
    .tsb-tg-chat-list::-webkit-scrollbar-thumb,
    .tsb-tg-special-body::-webkit-scrollbar-thumb,
    .tsb-tg-feed::-webkit-scrollbar-thumb,
    .tsb-tg-drawer-body::-webkit-scrollbar-thumb {
      border-radius: 999px !important;
      background: linear-gradient(180deg, #38d3ff 0%, #a855f7 50%, #ff4d88 100%) !important;
      border: 2px solid rgba(8, 19, 41, 0.88) !important;
      box-shadow: 0 0 12px rgba(255, 77, 136, 0.42) !important;
    }
    #tsb-sfb-list::-webkit-scrollbar-thumb:hover,
    #tsb-sfb-caption::-webkit-scrollbar-thumb:hover,
    .tsb-uq-body::-webkit-scrollbar-thumb:hover,
    .tsb-uq-group-items::-webkit-scrollbar-thumb:hover,
    .tsb-tg-chat-list::-webkit-scrollbar-thumb:hover,
    .tsb-tg-special-body::-webkit-scrollbar-thumb:hover,
    .tsb-tg-feed::-webkit-scrollbar-thumb:hover,
    .tsb-tg-drawer-body::-webkit-scrollbar-thumb:hover {
      background: linear-gradient(180deg, #66e2ff 0%, #c084fc 50%, #ff79ab 100%) !important;
      box-shadow: 0 0 16px rgba(255, 121, 171, 0.60) !important;
    }
    #tsb-sfb-list::-webkit-scrollbar-corner,
    .tsb-uq-body::-webkit-scrollbar-corner,
    .tsb-uq-group-items::-webkit-scrollbar-corner {
      background: transparent !important;
    }
    .tsb-sfb-row {
      display: flex; align-items: center; gap: 12px; padding: 7px 6px; border-radius: 10px;
    }
    .tsb-sfb-row:hover { background: rgba(30, 58, 95, 0.35); }
    .tsb-sfb-file-ic {
      width: 42px; height: 42px; border-radius: 50%; flex-shrink: 0;
      background: rgba(99, 102, 241, 0.22); color: #e2e8f0;
      display: flex; align-items: center; justify-content: center; overflow: hidden;
    }
    .tsb-sfb-file-ic img { width: 100%; height: 100%; object-fit: cover; }
    .tsb-sfb-meta { flex: 1; min-width: 0; }
    .tsb-sfb-name {
      font-size: 13.5px; font-weight: 600; color: #f1f5f9;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tsb-sfb-size { font-size: 12px; color: #8ea6cb; margin-top: 2px; }
    .tsb-sfb-group-row {
      display: flex; align-items: center; gap: 10px; padding: 10px 20px 6px;
      font-size: 13.5px; color: #e2e8f0; cursor: pointer; user-select: none;
    }
    .tsb-sfb-group-row input[type="checkbox"] {
      width: 17px; height: 17px; accent-color: var(--tsb-accent, #e11d48); cursor: pointer;
    }
    .tsb-sfb-cap-wrap {
      padding: 6px 20px 10px;
    }
    .tsb-sfb-cap-lbl {
      font-size: 12px; font-weight: 600; color: var(--tsb-accent, #e11d48); margin-bottom: 4px;
    }
    .tsb-sfb-cap-row {
      display: flex; align-items: flex-end; gap: 8px;
      border-bottom: 2px solid var(--tsb-accent, #e11d48); padding-bottom: 5px;
    }
    #tsb-sfb-caption {
      flex: 1; background: transparent; border: none; outline: none;
      color: #f8fafc; font-size: 13.5px; resize: none; min-height: 22px; max-height: 90px;
      font-family: inherit;
    }
    .tsb-sfb-ftr {
      display: flex; align-items: center; justify-content: space-between;
      padding: 10px 18px 14px;
    }
    .tsb-sfb-btn {
      background: transparent; border: none; color: var(--tsb-accent, #e11d48);
      font-size: 13.5px; font-weight: 700; padding: 7px 14px; border-radius: 8px; cursor: pointer;
    }
    .tsb-sfb-btn:hover { background: rgba(225, 29, 72, 0.14); }
    .tsb-sfb-btn.muted { color: #94a3b8; }
    .tsb-sfb-btn.muted:hover { background: rgba(148,163,184,0.12); color: #fff; }

    /* =====================================================================
       1:1 Telegram 2-Column Layout Overhaul (Images 2 & 3 in TSB Dark Navy)
       ===================================================================== */
    body.tsb-tg-v421 .sidebar { display: none !important; }
    body.tsb-tg-v421 .main-content,
    body.tsb-tg-v421 main {
      margin-left: 0 !important; width: 100% !important; max-width: 100% !important;
      padding: 0 !important;
    }
    body.tsb-tg-v421 .topbar,
    body.tsb-tg-v421 header.header { display: none !important; }

    /* Persistent Global Topbar with ☰ Menu Button for Dashboard & Settings */
    #tsb-subpage-topbar {
      position: sticky; top: 0; z-index: 900;
      display: none; align-items: center; justify-content: space-between; gap: 14px;
      height: 54px; padding: 0 18px;
      background: #0f182c; border-bottom: 1px solid #1d2f52;
      box-shadow: 0 2px 10px rgba(0,0,0,0.28);
    }
    #tsb-subpage-topbar.visible { display: flex !important; }
    .tsb-subpage-left { display: flex; align-items: center; gap: 12px; }
    #tsb-global-menu-btn {
      width: 36px; height: 36px; border-radius: 10px;
      background: #14223d; border: 1px solid #263c66; color: #e2e8f0;
      font-size: 18px; display: inline-flex; align-items: center; justify-content: center;
      cursor: pointer; transition: background 0.15s, border-color 0.15s;
    }
    #tsb-global-menu-btn:hover { background: #1e3154; border-color: var(--tsb-accent, #e11d48); color: #fff; }
    #tsb-subpage-title {
      font-size: 16px; font-weight: 800; color: #f8fafc; letter-spacing: 0.2px;
    }
    #tsb-subpage-back-chats {
      background: var(--tsb-accent, #e11d48); color: #fff; border: none;
      border-radius: 9px; padding: 7px 14px; font-size: 13px; font-weight: 700;
      cursor: pointer; transition: opacity 0.15s;
    }
    #tsb-subpage-back-chats:hover { opacity: 0.9; }
    body.tsb-tg-v421 #page-dashboard,
    body.tsb-tg-v421 #view-dashboard,
    body.tsb-tg-v421 #page-settings,
    body.tsb-tg-v421 #view-settings,
    body.tsb-tg-v421 .page-section:not(#page-channel):not(#view-channel-browser) {
      padding: 20px 26px !important;
    }
    body.tsb-tg-v421 #page-dashboard > h1:first-child,
    body.tsb-tg-v421 #view-dashboard > h1:first-child,
    body.tsb-tg-v421 #page-settings > h1:first-child,
    body.tsb-tg-v421 #view-settings > h1:first-child {
      margin-top: 0 !important;
    }

    /* Telegram Hamburger Drawer (folds Dashboard / Items List / Settings) */
    #tsb-tg-drawer-backdrop {
      position: fixed; inset: 0; z-index: 10025; display: none;
      background: rgba(4, 8, 18, 0.55); backdrop-filter: blur(2px);
    }
    #tsb-tg-drawer-backdrop.open { display: block; }
    #tsb-tg-drawer {
      position: fixed; top: 0; left: 0; bottom: 0; width: 270px; z-index: 10026;
      background: #0d1526; border-right: 1px solid #1e3154;
      transform: translateX(-100%); transition: transform 0.2s ease;
      display: flex; flex-direction: column; padding: 16px 12px; gap: 6px;
      box-shadow: 12px 0 36px rgba(0,0,0,0.55);
    }
    #tsb-tg-drawer.open { transform: translateX(0); }
    .tsb-tg-drawer-hdr {
      display: flex; align-items: center; justify-content: space-between;
      padding: 6px 10px 14px; border-bottom: 1px solid #1e3154; margin-bottom: 6px;
    }
    .tsb-tg-drawer-brand { font-size: 16px; font-weight: 800; color: #f8fafc; }
    .tsb-tg-drawer-brand span { color: var(--tsb-accent, #e11d48); }
    .tsb-tg-drawer-item {
      display: flex; align-items: center; gap: 10px; padding: 10px 14px;
      border-radius: 10px; border: none; background: transparent;
      color: #cbd5e1; font-size: 14px; font-weight: 600; cursor: pointer; text-align: left;
    }
    .tsb-tg-drawer-item:hover { background: #16233d; color: #fff; }
    .tsb-tg-drawer-item.active { background: var(--tsb-accent, #e11d48); color: #fff; }

    /* Master 2-Column Telegram Workspace Shell */
    #tsb-tg-shell {
      display: flex; width: 100%; height: 100vh; overflow: hidden;
      background: #0b1222; color: #e2e8f0;
    }
    #tsb-tg-left-pane {
      width: 315px; min-width: 0; max-width: none; flex-shrink: 0;
      display: flex; flex-direction: column; height: 100%; overflow: hidden;
      background: #0e1628; border-right: none; position: relative;
    }
    /* v4.30.0 Box 1 & Box 2 Draggable Split Resizers */
    #tsb-resizer-v {
      width: 6px; flex-shrink: 0; cursor: col-resize; position: relative;
      background: #13203a; border-left: 1px solid #1d2f52; border-right: 1px solid #1d2f52;
      transition: background 0.14s ease; z-index: 20; user-select: none;
    }
    #tsb-resizer-v:hover, #tsb-resizer-v.dragging {
      background: var(--tsb-accent, #e11d48);
    }
    #tsb-resizer-h {
      height: 6px; flex-shrink: 0; cursor: row-resize; position: relative;
      background: #13203a; border-top: 1px solid #1e3154; border-bottom: 1px solid #1e3154;
      transition: background 0.14s ease; z-index: 20; user-select: none;
    }
    #tsb-resizer-h:hover, #tsb-resizer-h.dragging {
      background: var(--tsb-accent, #e11d48);
    }
    body.tsb-resizing-v, body.tsb-resizing-v * { cursor: col-resize !important; user-select: none !important; }
    body.tsb-resizing-h, body.tsb-resizing-h * { cursor: row-resize !important; user-select: none !important; }
    body.tsb-drag-selecting, body.tsb-drag-selecting * { user-select: none !important; -webkit-user-select: none !important; }
    /* v4.30.0 Box 3 Item Filtration Dropdown (between A/a and Search bar) */
    #tsb-box7-type-wrap { position: relative; flex-shrink: 0; }
    #tsb-box7-type-btn {
      height: 34px; padding: 0 8px; border-radius: 8px; border: 1px solid #22355a;
      background: #131f38; color: #e2e8f0; font-size: 11.5px; font-weight: 700;
      cursor: pointer; display: inline-flex; align-items: center; gap: 4px;
      white-space: nowrap; transition: background 0.12s, border-color 0.12s;
    }
    #tsb-box7-type-btn:hover { background: #1c2e52; border-color: #3b5998; }
    #tsb-box7-type-btn.filtered { background: var(--tsb-accent, #e11d48); border-color: var(--tsb-accent, #e11d48); color: #fff; }
    #tsb-box7-type-menu {
      position: absolute; top: 38px; left: 0; min-width: 215px; z-index: 1200;
      background: #101b33; border: 1px solid #2a4374; border-radius: 10px;
      box-shadow: 0 12px 28px rgba(0,0,0,0.55); padding: 6px; display: none;
    }
    #tsb-box7-type-menu.open { display: block; }
    .tsb-type-opt {
      display: flex; align-items: center; justify-content: space-between; gap: 8px;
      width: 100%; padding: 7px 10px; border: none; border-radius: 7px;
      background: transparent; color: #e2e8f0; font-size: 12.5px; font-weight: 600;
      cursor: pointer; text-align: left;
    }
    .tsb-type-opt:hover { background: #1b2c4e; }
    .tsb-type-opt.active { background: rgba(225,29,72,0.22); color: #fff; outline: 1px solid rgba(225,29,72,0.6); }
    .tsb-type-cnt {
      font-size: 11px; color: #94a3b8; background: #0a1222; padding: 1px 6px; border-radius: 10px;
    }
    .tsb-type-subwrap {
      margin-top: 6px; padding-top: 6px; border-top: 1px solid #1e3154;
      display: flex; flex-wrap: wrap; gap: 4px;
    }
    .tsb-type-subchip {
      padding: 3px 7px; border-radius: 6px; border: 1px solid #243b66;
      background: #0b1426; color: #93c5fd; font-size: 11px; font-weight: 600; cursor: pointer;
    }
    .tsb-type-subchip:hover { background: #172746; }
    .tsb-type-subchip.active { background: #2563eb; border-color: #3b82f6; color: #fff; }
    /* v4.32.0 Grouped Hierarchical Upload Queue (Scrollable Groups + Avg Speed & ETA) */
    .tsb-uq-group {
      background: #0d172b; border: 1px solid #1f3358; border-radius: 10px;
      margin-bottom: 4px; flex-shrink: 0; display: flex; flex-direction: column; overflow: hidden;
    }
    .tsb-uq-group-hdr {
      display: flex; align-items: center; justify-content: space-between; gap: 10px;
      padding: 8px 12px; background: #132240; border-bottom: 1px solid #1f3358; flex-shrink: 0;
    }
    .tsb-uq-group-title {
      font-size: 13px; font-weight: 800; color: #f8fafc; word-break: break-word; min-width: 0; flex: 1;
    }
    .tsb-uq-grp-reply { font-weight: 600; color: #93c5fd; }
    .tsb-uq-group-metrics {
      display: inline-flex; align-items: center; gap: 6px; flex-wrap: wrap; justify-content: flex-end; flex-shrink: 0;
    }
    .tsb-uq-group-speed {
      font-size: 11px; font-weight: 700; color: #38bdf8; white-space: nowrap;
      font-variant-numeric: tabular-nums; min-width: 215px; text-align: center; box-sizing: border-box;
      background: rgba(14, 165, 233, 0.14); border: 1px solid rgba(56, 189, 248, 0.32);
      padding: 2px 10px; border-radius: 99px;
    }
    .tsb-uq-group-stat {
      font-size: 11px; font-weight: 700; color: #94a3b8; white-space: nowrap;
      font-variant-numeric: tabular-nums;
      background: #0b1324; padding: 2px 8px; border-radius: 99px;
    }
    .tsb-uq-meta { font-variant-numeric: tabular-nums; }
    .tsb-uq-group-items {
      padding: 6px 10px; display: flex; flex-direction: column; gap: 6px;
      max-height: 300px; overflow-y: auto; overscroll-behavior: contain;
      scrollbar-width: thin; scrollbar-color: #334e80 #0a1222;
    }
    .tsb-uq-group-items::-webkit-scrollbar { width: 7px; }
    .tsb-uq-group-items::-webkit-scrollbar-track { background: #0a1222; border-radius: 4px; }
    .tsb-uq-group-items::-webkit-scrollbar-thumb { background: #334e80; border-radius: 4px; }
    .tsb-uq-group-items::-webkit-scrollbar-thumb:hover { background: #4b6fb0; }
    .tsb-uq-tree-item {
      padding: 7px 10px !important; border-left: 2px solid #2a4577 !important;
      background: #0a1222 !important; border-radius: 6px !important; margin: 0 !important;
    }
    .tsb-uq-tree-name {
      min-width: 0; flex: 1; font-size: 12.5px; line-height: 1.35; word-break: break-word;
    }
    .tsb-uq-item-idx { font-weight: 800; color: #f43f5e; margin-right: 4px; }
    .tsb-uq-fname-full { font-weight: 600; color: #f1f5f9; word-break: break-all; }
    .tsb-uq-tree-sub { margin-left: 14px; margin-top: 5px; }
    /* Box 7: Hamburger + A/a + Search + Chat Scope Filter */
    #tsb-box7-wrap {
      padding: 10px 10px 8px; border-bottom: 1px solid #1a2a4a;
      display: flex; flex-direction: column; gap: 6px; flex-shrink: 0;
    }
    .tsb-box7-row {
      display: flex; align-items: center; gap: 6px;
    }
    #tsb-tg-menu-btn {
      width: 34px; height: 34px; border-radius: 8px; border: 1px solid #22355a;
      background: #131f38; color: #e2e8f0; font-size: 17px; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center; flex-shrink: 0;
    }
    #tsb-tg-menu-btn:hover { background: #1c2e52; color: #fff; }
    #tsb-box7-case {
      height: 34px; padding: 0 8px; border-radius: 8px; border: 1px solid #22355a;
      background: #131f38; color: #94a3b8; font-size: 12px; font-weight: 700;
      cursor: pointer; flex-shrink: 0;
    }
    #tsb-box7-case.active { background: var(--tsb-accent, #e11d48); border-color: var(--tsb-accent, #e11d48); color: #fff; }
    .tsb-box7-searchbox {
      flex: 1; min-width: 0; display: flex; align-items: center; gap: 6px;
      background: #09101f; border: 1px solid #22355a; border-radius: 18px;
      padding: 0 10px; height: 34px;
    }
    .tsb-box7-searchbox:focus-within { border-color: var(--tsb-accent, #e11d48); }
    #tsb-box7-input {
      flex: 1; min-width: 0; background: transparent; border: none; outline: none;
      color: #f1f5f9; font-size: 12.5px;
    }
    #tsb-box7-clear {
      background: transparent; border: none; color: #64748b; cursor: pointer;
      font-size: 13px; display: none; padding: 0 2px;
    }
    #tsb-box7-clear.vis { display: inline-block; }
    .tsb-box7-filter-row {
      display: flex; align-items: center; gap: 6px; font-size: 11.5px; color: #8ea6cb;
    }
    #tsb-box7-scope {
      flex: 1; background: #09101f; border: 1px solid #1e3154; color: #cbd5e1;
      border-radius: 7px; padding: 3px 6px; font-size: 11.5px; outline: none;
    }

    /* Box 8 Section B: Added Channels/Groups/Chats List (Telegram dialogs_row) */
    #tsb-box8-chats {
      flex: 1 1 0; min-height: 80px; overflow-y: auto; padding: 6px;
      display: flex; flex-direction: column; gap: 2px;
    }
    .tsb-dlg-row {
      display: flex; align-items: center; gap: 10px; padding: 8px 10px;
      border-radius: 10px; cursor: pointer; user-select: none; touch-action: none;
      transition: background 0.12s;
    }
    .tsb-dlg-row:hover { background: #15223d; }
    .tsb-dlg-row.active { background: var(--tsb-accent, #e11d48); color: #fff; }
    .tsb-dlg-row.drag-over { outline: 2px dashed #38bdf8; }
    .tsb-dlg-av {
      width: 38px; height: 38px; border-radius: 50%; flex-shrink: 0;
      display: flex; align-items: center; justify-content: center;
      font-weight: 800; font-size: 13.5px; color: #fff;
      background: linear-gradient(135deg, #2563eb, #7c3aed);
    }
    .tsb-dlg-row.active .tsb-dlg-av { background: rgba(255,255,255,0.22); }
    .tsb-dlg-info { flex: 1; min-width: 0; }
    .tsb-dlg-title {
      font-size: 13.5px; font-weight: 700; color: #f1f5f9;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tsb-dlg-sub {
      font-size: 11.5px; color: #8ea6cb; margin-top: 2px;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    .tsb-dlg-row.active .tsb-dlg-sub { color: rgba(255,255,255,0.84); }

    /* Box 8 Section C: Specially Selected Messages (Multi-Item Scrollable) */
    #tsb-box8-special-wrap {
      flex: 0 0 auto; height: 38%; min-height: 0; max-height: none;
      display: flex; flex-direction: column;
      border-top: none; background: #0b1324; overflow: hidden;
    }
    #tsb-box8-special-list table { width: 100%; table-layout: auto; }
    .tsb-spec-hdr {
      display: flex; align-items: center; justify-content: space-between;
      padding: 8px 12px 6px; font-size: 11.5px; font-weight: 700;
      color: #93c5fd; text-transform: uppercase; letter-spacing: 0.4px; flex-shrink: 0;
    }
    #tsb-box8-special-list {
      flex: 1; overflow-y: auto; padding: 0 8px 8px;
      display: flex; flex-direction: column; gap: 6px;
    }
    .tsb-spec-card {
      background: #111c34; border: 1px solid #203459; border-left: 3px solid var(--tsb-accent, #e11d48);
      border-radius: 8px; padding: 7px 9px; font-size: 12px;
    }
    .tsb-spec-card-top {
      display: flex; align-items: center; justify-content: space-between; gap: 6px; margin-bottom: 4px;
    }
    .tsb-spec-chan {
      font-size: 11px; font-weight: 700; color: #7dd3fc;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis; flex: 1;
    }
    .tsb-spec-act {
      background: transparent; border: none; color: #94a3b8; cursor: pointer;
      padding: 2px 4px; border-radius: 5px; display: inline-flex; align-items: center;
    }
    .tsb-spec-act:hover { background: #1e3154; color: #fff; }
    .tsb-spec-body {
      color: #e2e8f0; line-height: 1.45; word-break: break-word;
      white-space: pre-wrap; max-height: none; overflow-y: visible;
    }
    #tsb-box8-special-wrap { min-height: 0 !important; max-height: none !important; }
    body.tsb-tg-v421 .telegram-composer,
    body.tsb-tg-v421 .tsb-wysiwyg-input,
    body.tsb-tg-v421 #channel-compose-input {
      user-select: text !important;
      -webkit-user-select: text !important;
    }
    .tsb-dlg-drag {
      width: 18px; flex-shrink: 0; display: inline-flex; align-items: center; justify-content: center;
      color: #64748b; font-size: 13px; letter-spacing: -1px; cursor: grab; user-select: none;
      padding: 4px 2px; border-radius: 5px; touch-action: none;
    }
    .tsb-dlg-drag:hover { color: #93c5fd; background: rgba(148,163,184,0.14); }
    .tsb-dlg-row.tsb-dlg-dragging { opacity: 0.42; outline: 1px dashed #38bdf8; }
    .tsb-dlg-row.tsb-dlg-drop-above { border-top: 2px solid #38bdf8 !important; }
    .tsb-dlg-row.tsb-dlg-drop-below { border-bottom: 2px solid #38bdf8 !important; }

    /* Right Column: Box 3 + Box 5 Header + Pinned Bar + Full-Width Area 1 + Composer */
    #tsb-tg-right-pane {
      flex: 1; min-width: 0; display: flex; flex-direction: column; height: 100%;
      background: #0b1222;
    }
    #tsb-tg-chat-hdr {
      display: flex; align-items: center; justify-content: space-between; gap: 12px;
      padding: 10px 18px; background: #0f182c; border-bottom: 1px solid #1d2f52;
      flex-shrink: 0; min-height: 54px;
    }
    .tsb-hdr-left { display: flex; align-items: baseline; gap: 14px; min-width: 0; flex: 1; }
    #tsb-box3-title {
      font-size: 15.5px; font-weight: 800; color: #f8fafc;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
      max-width: 100%;
    }
    #tsb-box5-status {
      font-size: 12px; color: #8ea6cb; white-space: nowrap;
      overflow: hidden; text-overflow: ellipsis; min-width: 0; flex: 1 1 auto;
    }
    .tsb-hdr-right { display: flex; align-items: center; gap: 8px; flex-shrink: 0; }

    /* Remove Box 6 Properties Panel & Legacy Top Controls completely in Telegram mode */
    body.tsb-tg-v421 #channel-detail,
    body.tsb-tg-v421 .channel-inspector,
    body.tsb-tg-v421 .channel-props-panel,
    body.tsb-tg-v421 .channel-toolbar-legacy { display: none !important; }
    body.tsb-tg-v421 .tg-actions { display: none !important; }

    /* Area 1: Full-width Telegram Chat Feed with optional wallpaper */
    body.tsb-tg-v421 #channel-items {
      flex: 1 1 0 !important;
      width: 100% !important;
      max-width: 100% !important;
      height: 0 !important;
      max-height: none !important;
      min-height: 0 !important;
      margin: 0 !important;
      border: none !important;
      border-radius: 0 !important;
      background-image: var(--tsb-chat-bg, none) !important;
      background-size: cover !important;
      background-position: center !important;
      padding: 14px 22px !important;
      overflow-y: auto !important;
    }
    body.tsb-tg-v421 .telegram-composer {
      flex-shrink: 0 !important;
      margin: 0 !important;
      border-radius: 0 !important;
      border-left: none !important;
      border-right: none !important;
      border-bottom: none !important;
      border-top: 1px solid #1d2f52 !important;
      background: #0f182c !important;
      padding: 10px 16px !important;
    }
    body.tsb-tg-v421 .tg-upload-drop-hint {
      display: none !important;
    }
    body.tsb-tg-v421 .tg-msg-row {
      max-width: 720px;
      background: rgba(17, 28, 52, 0.92) !important;
      border: 1px solid rgba(51, 78, 128, 0.55) !important;
      border-radius: 14px !important;
      transition: background 0.1s ease, border-color 0.1s ease, box-shadow 0.1s ease;
    }
    body.tsb-tg-v421 .tg-msg-row.selected {
      background: rgba(37, 99, 235, 0.30) !important;
      border-color: #38bdf8 !important;
      box-shadow: 0 0 0 2px rgba(56, 189, 248, 0.55) !important;
    }
    body.tsb-tg-v421 .tg-msg-row.selected .tg-order-badge {
      display: inline-flex !important;
      background: #0284c7 !important;
      color: #ffffff !important;
    }
    body.tsb-tg-v421 .tg-msg-row.tsb-jump-flash {
      outline: 2px solid var(--tsb-accent, #e11d48) !important;
      box-shadow: 0 0 0 4px rgba(225, 29, 72, 0.25) !important;
    }

    /* =====================================================================
       v4.22.0: 100vh Viewport Lock (Zero Outer Scrollbar) + 1:1 Telegram Bubbles
       ===================================================================== */
    html:has(body.tsb-tg-v421),
    body.tsb-tg-v421 {
      height: 100vh !important;
      max-height: 100vh !important;
      overflow: hidden !important;
      margin: 0 !important;
      padding: 0 !important;
    }
    body.tsb-tg-v421 .app-shell,
    body.tsb-tg-v421 .layout,
    body.tsb-tg-v421 .main-content,
    body.tsb-tg-v421 main {
      height: 100vh !important;
      max-height: 100vh !important;
      overflow: hidden !important;
      display: flex !important;
      flex-direction: column !important;
    }
    body.tsb-tg-v421 #page-dashboard,
    body.tsb-tg-v421 #view-dashboard,
    body.tsb-tg-v421 #page-settings,
    body.tsb-tg-v421 #view-settings {
      flex: 1 1 0 !important;
      min-height: 0 !important;
      overflow-y: auto !important;
    }
    body.tsb-tg-v421 #page-channel,
    body.tsb-tg-v421 #view-channel-browser {
      flex: 1 1 0 !important;
      height: 100vh !important;
      max-height: 100vh !important;
      min-height: 0 !important;
      overflow: hidden !important;
      padding: 0 !important;
      margin: 0 !important;
    }
    body.tsb-tg-v421 #tsb-tg-shell {
      height: 100vh !important;
      max-height: 100vh !important;
      overflow: hidden !important;
    }
    body.tsb-tg-v421 #tsb-tg-right-pane {
      position: relative !important;
      height: 100vh !important;
      max-height: 100vh !important;
      overflow: hidden !important;
    }

    .tsb-box3-stack { display: flex; flex-direction: column; min-width: 0; flex-shrink: 0; max-width: 48%; }
    #tsb-box3-sub { font-size: 11.5px; color: #7e97bd; line-height: 1.2; margin-top: 1px; }
    .tsb-hdr-ico-btn {
      width: 32px; height: 32px; border-radius: 50%;
      background: transparent; border: none; color: #94a3b8;
      font-size: 15px; display: inline-flex; align-items: center; justify-content: center;
      cursor: pointer; transition: background 0.14s, color 0.14s;
    }
    .tsb-hdr-ico-btn:hover { background: #1a2946; color: #fff; }

    #tsb-pinned-bar {
      display: none; align-items: center; justify-content: space-between; gap: 10px;
      padding: 7px 16px; background: #131f38; border-bottom: 1px solid #1d2f52;
      flex-shrink: 0; cursor: pointer;
    }
    #tsb-pinned-bar.visible { display: flex; }
    .tsb-pin-left {
      display: flex; align-items: center; gap: 10px; min-width: 0; flex: 1;
      border-left: 3px solid var(--tsb-accent, #e11d48); padding-left: 10px;
    }
    .tsb-pin-label { font-size: 11.5px; font-weight: 700; color: var(--tsb-accent, #e11d48); line-height: 1.2; }
    .tsb-pin-text {
      font-size: 12.5px; color: #e2e8f0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    #tsb-pin-close {
      background: transparent; border: none; color: #8ea6cb; font-size: 15px;
      cursor: pointer; padding: 4px 6px; border-radius: 6px;
    }
    #tsb-pin-close:hover { background: #1e3154; color: #fff; }

    #tsb-box8-chats { overflow-x: hidden !important; }
    .tsb-dlg-row { min-width: 0; max-width: 100%; box-sizing: border-box; overflow: hidden; }
    .tsb-dlg-meta { min-width: 0 !important; flex: 1 1 0 !important; overflow: hidden !important; }
    .tsb-dlg-title { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
    .tsb-dlg-av { position: relative; overflow: hidden; flex-shrink: 0; }
    .tsb-dlg-av img {
      width: 100%; height: 100%; object-fit: cover; border-radius: 50%; display: block;
    }
    .tsb-dlg-top {
      display: flex; align-items: center; justify-content: space-between; gap: 6px; min-width: 0;
    }
    .tsb-dlg-title-wrap {
      display: flex; align-items: center; gap: 5px; min-width: 0; flex: 1;
    }
    .tsb-dlg-type-ico { font-size: 12px; opacity: 0.85; flex-shrink: 0; }
    .tsb-dlg-date { font-size: 11px; color: #7e97bd; flex-shrink: 0; display: inline-flex; align-items: center; gap: 3px; }
    .tsb-dlg-ticks { color: #38bdf8; font-size: 11px; font-weight: 700; }
    .tsb-dlg-bot {
      display: flex; align-items: center; justify-content: space-between; gap: 6px; margin-top: 2px;
    }
    .tsb-dlg-preview {
      font-size: 12px; color: #8ea6cb; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; flex: 1;
    }
    .tsb-dlg-row.active .tsb-dlg-preview,
    .tsb-dlg-row.active .tsb-dlg-date { color: rgba(255,255,255,0.86); }
    .tsb-dlg-unread {
      background: var(--tsb-accent, #e11d48); color: #fff; font-size: 10.5px; font-weight: 800;
      padding: 1px 6px; border-radius: 10px; flex-shrink: 0;
    }
    .tsb-dlg-pin { font-size: 11px; opacity: 0.72; flex-shrink: 0; }

    body.tsb-tg-v421 .tg-msg-row.tg-bubble-card {
      position: relative !important;
      display: flex !important;
      flex-direction: column !important;
      align-items: stretch !important;
      width: fit-content !important;
      min-width: 300px !important;
      max-width: 480px !important;
      padding: 0 !important;
      margin: 0 0 10px 0 !important;
      gap: 0 !important;
      background: rgba(20, 31, 56, 0.94) !important;
      border: 1px solid rgba(56, 86, 140, 0.48) !important;
      border-radius: 14px !important;
      overflow: visible !important;
    }
    body.tsb-tg-v421 .tg-msg-row.tg-bubble-card.selected {
      background: rgba(37, 99, 235, 0.28) !important;
      border-color: #38bdf8 !important;
      box-shadow: 0 0 0 2px rgba(56, 189, 248, 0.55) !important;
    }
    body.tsb-tg-v421 .tg-msg-row.tg-bubble-card.selected .tg-order-badge {
      display: inline-flex !important;
      left: auto !important;
      right: 10px !important;
      top: 8px !important;
      background: #0284c7 !important;
      color: #ffffff !important;
    }
    body.tsb-tg-v421 .tg-bubble-sender {
      padding: 8px 13px 5px;
      font-size: 13px; font-weight: 800; color: #60a5fa;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    body.tsb-tg-v421 .tg-media-stage {
      position: relative; width: 100%; background: #050a14;
      overflow: hidden; display: flex; align-items: center; justify-content: center;
    }
    body.tsb-tg-v421 .tg-media-photo .tg-media-img {
      width: 100%; max-height: 360px; object-fit: contain; display: block; background: #070d19;
    }
    body.tsb-tg-v421 .tg-media-video {
      min-height: 220px; max-height: 320px; background: #000;
    }
    body.tsb-tg-v421 .tg-media-video .tg-media-img {
      width: 100%; max-height: 320px; object-fit: cover; display: block;
    }
    body.tsb-tg-v421 .tg-vid-overlay-info {
      position: absolute; top: 10px; left: 10px; z-index: 3;
      display: flex; align-items: center; gap: 8px;
      background: rgba(5, 10, 20, 0.68); backdrop-filter: blur(4px);
      padding: 5px 10px; border-radius: 10px; color: #f8fafc;
    }
    body.tsb-tg-v421 .tg-vid-dl-ico {
      background: rgba(255,255,255,0.14); border: none; color: #fff;
      width: 24px; height: 24px; border-radius: 50%; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center; font-size: 13px; font-weight: 800;
    }
    body.tsb-tg-v421 .tg-vid-dl-ico:hover { background: var(--tsb-accent, #e11d48); }
    body.tsb-tg-v421 .tg-vid-meta-lines { display: flex; flex-direction: column; line-height: 1.2; }
    body.tsb-tg-v421 .tg-vid-dur { font-size: 12px; font-weight: 700; }
    body.tsb-tg-v421 .tg-vid-sz { font-size: 11px; color: #cbd5e1; }
    body.tsb-tg-v421 .tg-vid-play-center {
      position: absolute; inset: 0; display: flex; align-items: center; justify-content: center;
      background: transparent; border: none; cursor: pointer; z-index: 2;
    }
    body.tsb-tg-v421 .tg-vid-play-center .tg-play-circle {
      width: 52px; height: 52px; border-radius: 50%;
      background: rgba(10, 16, 30, 0.68); border: 1.5px solid rgba(255,255,255,0.28);
      display: inline-flex; align-items: center; justify-content: center;
      transition: transform 0.14s, background 0.14s;
    }
    body.tsb-tg-v421 .tg-vid-play-center:hover .tg-play-circle {
      transform: scale(1.08); background: var(--tsb-accent, #e11d48);
    }
    body.tsb-tg-v421 .tg-doc-attach {
      display: flex; align-items: center; gap: 12px; padding: 8px 13px;
    }
    body.tsb-tg-v421 .tg-doc-circle {
      width: 42px; height: 42px; border-radius: 50%; flex-shrink: 0;
      background: var(--tsb-accent, #e11d48); color: #fff; border: none;
      font-size: 16px; font-weight: 800; cursor: pointer;
      display: inline-flex; align-items: center; justify-content: center;
    }
    body.tsb-tg-v421 .tg-doc-meta { min-width: 0; flex: 1; }
    body.tsb-tg-v421 .tg-doc-name {
      font-size: 13px; font-weight: 700; color: #f1f5f9;
      white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    }
    body.tsb-tg-v421 .tg-doc-sub { font-size: 11.5px; color: #8ea6cb; margin-top: 2px; }
    body.tsb-tg-v421 .tg-bubble-body {
      padding: 8px 13px 7px; display: flex; flex-direction: column; gap: 5px;
    }
    body.tsb-tg-v421 .tg-bubble-body .tg-caption {
      font-size: 13.5px; line-height: 1.42; color: #f1f5f9; word-break: break-word;
    }
    body.tsb-tg-v421 .tg-bubble-foot {
      display: flex; align-items: center; justify-content: space-between; gap: 10px;
    }
    body.tsb-tg-v421 .tg-rx-row { display: flex; align-items: center; gap: 5px; flex-wrap: wrap; }
    body.tsb-tg-v421 .tg-rx-chip {
      background: rgba(225, 29, 72, 0.18); border: 1px solid rgba(225, 29, 72, 0.42);
      color: #f8fafc; border-radius: 12px; padding: 1px 7px; font-size: 11.5px; cursor: pointer;
    }
    body.tsb-tg-v421 .tg-bubble-foot .tg-meta-right {
      margin-left: auto; font-size: 11px; color: #8ea6cb; display: inline-flex; align-items: center; gap: 8px;
    }
    body.tsb-tg-v421 .tg-comment-strip {
      display: flex; align-items: center; justify-content: space-between; width: 100%;
      padding: 8px 13px; background: rgba(12, 20, 38, 0.55);
      border: none; border-top: 1px solid rgba(56, 86, 140, 0.38);
      border-radius: 0 0 14px 14px; color: #93c5fd; font-size: 12.5px; font-weight: 700;
      cursor: pointer; transition: background 0.14s;
    }
    body.tsb-tg-v421 .tg-comment-strip:hover { background: rgba(30, 49, 84, 0.72); color: #fff; }
    body.tsb-tg-v421 .tg-cs-left { display: inline-flex; align-items: center; gap: 7px; }
    body.tsb-tg-v421 .tg-cs-chev { font-size: 16px; opacity: 0.8; }
    body.tsb-tg-v421 .tg-float-fwd {
      position: absolute; right: -42px; bottom: 8px;
      width: 32px; height: 32px; border-radius: 50%;
      background: rgba(15, 24, 44, 0.86); border: 1px solid #263c66; color: #cbd5e1;
      font-size: 15px; display: inline-flex; align-items: center; justify-content: center;
      cursor: pointer; opacity: 0.85; transition: opacity 0.14s, background 0.14s;
    }
    body.tsb-tg-v421 .tg-float-fwd:hover { opacity: 1; background: var(--tsb-accent, #e11d48); color: #fff; border-color: transparent; }

    #tsb-scroll-bottom-btn {
      position: absolute; right: 22px; bottom: 82px; z-index: 30;
      width: 40px; height: 40px; border-radius: 50%;
      background: #14223d; border: 1px solid #2d4675; color: #f1f5f9;
      font-size: 18px; font-weight: 800; cursor: pointer;
      display: none; align-items: center; justify-content: center;
      box-shadow: 0 6px 18px rgba(0,0,0,0.45);
    }
    #tsb-scroll-bottom-btn.visible { display: inline-flex; }
    #tsb-scroll-bottom-btn:hover { background: var(--tsb-accent, #e11d48); border-color: transparent; }

    .tsb-comp-ico-btn {
      width: 34px; height: 34px; border-radius: 50%; flex-shrink: 0;
      background: transparent; border: none; color: #8ea6cb;
      font-size: 16px; display: inline-flex; align-items: center; justify-content: center;
      cursor: pointer; transition: background 0.14s, color 0.14s;
    }
    .tsb-comp-ico-btn:hover { background: #1a2946; color: #fff; }
    .tsb-comp-ico-btn.silent-on { color: var(--tsb-accent, #e11d48); background: rgba(225,29,72,0.16); }
  `;
  if (!document.getElementById('tsb-v421-css')) {
    const st = document.createElement('style');
    st.id = 'tsb-v421-css';
    st.textContent = V421_CSS;
    document.head.appendChild(st);
  }

  // =========================================================================
  // 23A. 1:1 Telegram SendFilesBox State & Modal Renderer
  // =========================================================================
  let __tsbSfbItems = []; // [{ id, name, size, file (File|null), nativePath (string), mode ('document'|'media'), thumbUrl }]
  let __tsbSfbSeq = 0;
  let __tsbSfbReplyCtx = { chatId: 0, replyToId: 0, replyLabel: '', editMessageId: 0, editLabel: '' };

  function captureSfbReplyContext() {
    // Issue #11: If Main Composer is in Edit Mode, capture editMessageId so dropped/picked file replaces attachment!
    if (typeof __tsbActiveCommentItem !== 'undefined' && __tsbActiveCommentItem && typeof __tsbCommentThreadInfo !== 'undefined') {
      const tcid = Number(__tsbCommentThreadInfo.thread_chat_id || __tsbActiveCommentItem.chat_id || getActiveChatId() || 0);
      const rmid = Number(__tsbCommentThreadInfo.reply_to_id || __tsbCommentThreadInfo.thread_root_id || __tsbActiveCommentItem.message_id || 0);
      const lbl = __tsbCommentThreadInfo.reply_to_label || (__tsbActiveCommentItem.text || __tsbActiveCommentItem.caption || `Thread #${rmid}`);
      __tsbSfbReplyCtx = { chatId: tcid, replyToId: rmid, replyLabel: lbl, editMessageId: 0, editLabel: '' };
      return;
    }
    const cid = Number(getActiveChatId() || 0);
    if (__tsbMainComposeMode && __tsbMainComposeMode.mode === 'edit' && __tsbMainComposeMode.item) {
      const it = __tsbMainComposeMode.item;
      const emid = Number(it.message_id || 0);
      const lbl = `Replace attachment on Message #${emid}: ${(it.file_name || it.text || it.caption || 'Message').slice(0, 64)}`;
      const origCap = String(it.text || it.caption || '');
      const composeInp = document.getElementById('channel-compose-input');
      const composeVal = composeInp ? String(composeInp.value || '') : '';
      const userEditedInMain = (composeVal && composeVal !== origCap);
      const curCap = userEditedInMain ? composeVal : origCap;
      const origEnts = Array.isArray(it.entities) ? it.entities : [];
      __tsbSfbReplyCtx = {
        chatId: cid, replyToId: 0, replyLabel: '', editMessageId: emid, editLabel: lbl,
        editCaption: curCap, editEntities: origEnts, editCaptionModified: userEditedInMain
      };
    } else if (__tsbMainComposeMode && __tsbMainComposeMode.mode === 'reply' && __tsbMainComposeMode.item) {
      const it = __tsbMainComposeMode.item;
      const rmid = Number(it.message_id || 0);
      const lbl = `${it.sender_name || getActiveChannelTitle() || ('#' + rmid)}: ${(it.text || it.caption || it.file_name || '(Media)').slice(0, 80)}`;
      __tsbSfbReplyCtx = { chatId: cid, replyToId: rmid, replyLabel: lbl, editMessageId: 0, editLabel: '' };
    } else {
      __tsbSfbReplyCtx = { chatId: cid, replyToId: 0, replyLabel: '', editMessageId: 0, editLabel: '' };
    }
  }

  function fmtBytesHuman(n) {
    const b = Number(n || 0);
    if (b >= 1073741824) return (b / 1073741824).toFixed(2) + ' GB';
    if (b >= 1048576) return (b / 1048576).toFixed(1) + ' MB';
    if (b >= 1024) return (b / 1024).toFixed(1) + ' KB';
    return b + ' B';
  }

  function ensureSendFilesBox() {
    let bg = document.getElementById('tsb-sfb-backdrop');
    if (bg) return bg;
    bg = document.createElement('div');
    bg.id = 'tsb-sfb-backdrop';
    bg.innerHTML = `
      <div id="tsb-sfb-modal" role="dialog" aria-modal="true">
        <div class="tsb-sfb-hdr">
          <span id="tsb-sfb-title">0 files selected</span>
          <div style="display:flex;align-items:center;gap:4px;">
            <button type="button" class="tsb-sfb-icon-btn" id="tsb-sfb-hdr-menu" title="Toggle Media / File mode">⋮</button>
            <button type="button" class="tsb-sfb-icon-btn" id="tsb-sfb-close" title="Close">✕</button>
          </div>
        </div>
        <div id="tsb-sfb-reply-bar">
          <span id="tsb-sfb-reply-text" style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap;"></span>
          <button type="button" class="tsb-sfb-icon-btn" id="tsb-sfb-reply-clear" title="Send without reply" style="width:22px;height:22px;font-size:12px;">✕</button>
        </div>
        <div id="tsb-sfb-list"></div>
        <label class="tsb-sfb-group-row">
          <input type="checkbox" id="tsb-sfb-group" checked>
          <span>Group items</span>
        </label>
        <label class="tsb-sfb-group-row" style="margin-top:2px;">
          <input type="checkbox" id="tsb-sfb-playable" checked>
          <span>Send videos &amp; photos as playable media (streamable)</span>
        </label>
        <div class="tsb-sfb-cap-wrap">
          <div class="tsb-sfb-cap-lbl">Caption</div>
          <div class="tsb-sfb-cap-row">
            <textarea id="tsb-sfb-caption" rows="1" placeholder=""></textarea>
            <button type="button" class="tsb-sfb-icon-btn" id="tsb-sfb-emoji" title="Insert emoji">☺</button>
          </div>
        </div>
        <div class="tsb-sfb-ftr">
          <button type="button" class="tsb-sfb-btn" id="tsb-sfb-add">Add</button>
          <div style="display:flex;gap:6px;">
            <button type="button" class="tsb-sfb-btn muted" id="tsb-sfb-cancel">Cancel</button>
            <button type="button" class="tsb-sfb-btn" id="tsb-sfb-send">Send</button>
          </div>
        </div>
      </div>
    `;
    document.body.appendChild(bg);

    // Point 6 (1:1 with Telegram Desktop send_files_box.cpp:935 setCloseByOutsideClick(false)):
    // Clicking outside #tsb-sfb-modal NEVER closes SendFilesBox — ONLY clicking X (#tsb-sfb-close) or Cancel closes it!
    bg.querySelector('#tsb-sfb-close').addEventListener('click', closeSendFilesBox);
    bg.querySelector('#tsb-sfb-cancel').addEventListener('click', closeSendFilesBox);
    bg.querySelector('#tsb-sfb-reply-clear').addEventListener('click', () => {
      __tsbSfbReplyCtx.replyToId = 0;
      __tsbSfbReplyCtx.replyLabel = '';
      renderSendFilesBox();
    });
    bg.querySelector('#tsb-sfb-add').addEventListener('click', () => triggerNativeOrBrowserFilePick(true));
    bg.querySelector('#tsb-sfb-emoji').addEventListener('click', () => {
      const cap = document.getElementById('tsb-sfb-caption');
      if (cap) { cap.value += '😊'; cap.focus(); }
    });
    bg.querySelector('#tsb-sfb-hdr-menu').addEventListener('click', () => {
      const allDoc = __tsbSfbItems.every(x => x.mode === 'document');
      const nextMode = allDoc ? 'media' : 'document';
      __tsbSfbItems.forEach(x => { x.mode = nextMode; });
      showTgToast(nextMode === 'media' ? 'Mode: Send as Media' : 'Mode: Send as Files (Original)');
      renderSendFilesBox();
    });
    bg.querySelector('#tsb-sfb-playable')?.addEventListener('change', (ev) => {
      const asMedia = !!ev.target.checked;
      __tsbSfbItems.forEach(x => {
        x.mode = (asMedia && isPlayableMediaFilename(x.name)) ? 'media' : 'document';
      });
      renderSendFilesBox();
    });
    bg.querySelector('#tsb-sfb-send').addEventListener('click', commitSendFilesBox);
    // Issue #25: Global Enter key commits & closes SendFilesBox (or closes if no items), Escape cancels cleanly
    if (!window.__tsbGlobalModalEnterBound) {
      window.__tsbGlobalModalEnterBound = true;
      document.addEventListener('keydown', (e) => {
        if (e.isComposing || e.ctrlKey || e.metaKey || e.altKey) return;
        const sfbBg = document.getElementById('tsb-sfb-backdrop');
        if (sfbBg && sfbBg.classList.contains('open')) {
          if (e.key === 'Escape') {
            e.preventDefault();
            closeSendFilesBox();
            return;
          }
          if (e.key === 'Enter' && !e.shiftKey) {
            e.preventDefault();
            e.stopPropagation();
            if (__tsbSfbItems.length > 0) commitSendFilesBox();
            else closeSendFilesBox();
            return;
          }
        }
        const playerBg = document.getElementById('tsb-player-modal-bg');
        if (playerBg && playerBg.classList.contains('open')) {
          if (e.key === 'Escape') {
            e.preventDefault();
            if (typeof playerBg.closePlayer === 'function') playerBg.closePlayer();
            return;
          }
          if (e.key === 'Enter' && !e.shiftKey) {
            e.preventDefault();
            if (typeof playerBg.closePlayer === 'function') playerBg.closePlayer();
            return;
          }
        }
        const dlgBg = document.getElementById('tsb-tg-dialog-bg');
        if (dlgBg && dlgBg.classList.contains('open') && e.key === 'Enter' && !e.shiftKey) {
          const activeTag = (document.activeElement && document.activeElement.tagName || '').toUpperCase();
          if (activeTag !== 'TEXTAREA') {
            e.preventDefault();
            const confirmBtn = dlgBg.querySelector('.tsb-tg-dlg-btn.primary, .tsb-tg-dlg-btn.danger, button.btn-primary, button[data-confirm="1"]');
            if (confirmBtn && !confirmBtn.disabled) confirmBtn.click();
            else closeTgDialog();
            return;
          }
        }
        const liveBg = document.getElementById('tsb-live-modal-bg');
        if (liveBg && liveBg.classList.contains('open')) {
          if (e.key === 'Escape' || (e.key === 'Enter' && !e.shiftKey)) {
            e.preventDefault();
            if (e.key === 'Enter') {
              document.getElementById('tsb-live-copy-btn')?.click();
            }
            liveBg.classList.remove('open');
            return;
          }
        }
      }, true);
    }
    return bg;
  }

  function isPlayableMediaFilename(name) {
    return /\.(mp4|m4v|mov|webm|mkv|avi|jpg|jpeg|png|webp|gif|mp3|m4a|ogg|flac|wav|aac|opus)$/i.test(String(name || ''));
  }

  function closeSendFilesBox() {
    const wasEditSfb = (__tsbSfbReplyCtx && __tsbSfbReplyCtx.editMessageId > 0);
    __tsbSfbItems = [];
    __tsbSfbReplyCtx = { chatId: 0, replyToId: 0, replyLabel: '', editMessageId: 0, editLabel: '', editCaption: '' };
    const bg = document.getElementById('tsb-sfb-backdrop');
    if (bg) bg.classList.remove('open');
    const m = document.getElementById('tsb-sfb-modal');
    if (m) m.classList.remove('sfb-drag-over');
    const capEl = document.getElementById('tsb-sfb-caption');
    if (capEl) capEl.value = '';
    // Issue #26: Exiting Replace Media pop-up ALWAYS clears Edit Mode & residual caption in #channel-compose-input
    if (wasEditSfb || (__tsbMainComposeMode && __tsbMainComposeMode.mode === 'edit')) {
      clearMainComposeMode(true);
    }
  }

  function renderSendFilesBox() {
    const bg = ensureSendFilesBox();
    const title = bg.querySelector('#tsb-sfb-title');
    const list = bg.querySelector('#tsb-sfb-list');
    const rbar = bg.querySelector('#tsb-sfb-reply-bar');
    const rtxt = bg.querySelector('#tsb-sfb-reply-text');
    const n = __tsbSfbItems.length;
    if (!n) {
      closeSendFilesBox();
      return;
    }
    const sendBtn = bg.querySelector('#tsb-sfb-send');
    if (__tsbSfbReplyCtx.editMessageId > 0) {
      title.textContent = `Replace Attachment (#${__tsbSfbReplyCtx.editMessageId})`;
      if (sendBtn) sendBtn.textContent = 'Replace Media';
      const capEl = bg.querySelector('#tsb-sfb-caption');
      if (capEl) {
        if (!capEl.dataset.tsbEditTracked) {
          capEl.dataset.tsbEditTracked = '1';
          capEl.addEventListener('input', () => {
            if (__tsbSfbReplyCtx && __tsbSfbReplyCtx.editMessageId > 0) {
              __tsbSfbReplyCtx.editCaptionModified = true;
            }
          });
        }
        if (!__tsbSfbReplyCtx.editCaptionModified && __tsbSfbReplyCtx.editCaption) {
          capEl.value = __tsbSfbReplyCtx.editCaption;
        }
      }
    } else {
      title.textContent = n === 1 ? '1 file selected' : `${n} files selected`;
      if (sendBtn) sendBtn.textContent = 'Send';
    }
    if (rbar && rtxt) {
      if (__tsbSfbReplyCtx.editMessageId > 0) {
        rtxt.textContent = `✎ ${__tsbSfbReplyCtx.editLabel || ('Replace attachment on #' + __tsbSfbReplyCtx.editMessageId)}`;
        rbar.classList.add('open');
      } else if (__tsbSfbReplyCtx.replyToId > 0) {
        rtxt.textContent = `↩ Replying to #${__tsbSfbReplyCtx.replyToId} — ${__tsbSfbReplyCtx.replyLabel || ''}`;
        rbar.classList.add('open');
      } else {
        rbar.classList.remove('open');
      }
    }
    list.innerHTML = '';
    __tsbSfbItems.forEach((item, idx) => {
      const row = document.createElement('div');
      row.className = 'tsb-sfb-row';
      row.innerHTML = `
        <div class="tsb-sfb-file-ic">
          ${item.thumbUrl ? `<img src="${item.thumbUrl}">` : `<svg viewBox="0 0 24 24" width="20" height="20" fill="currentColor"><path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8l-6-6zm1 7V3.5L19.5 9H15z"/></svg>`}
        </div>
        <div class="tsb-sfb-meta">
          <div class="tsb-sfb-name" title="${escHtml(item.name)}">${escHtml(item.name)}</div>
          <div class="tsb-sfb-size">${escHtml(fmtBytesHuman(item.size))}${item.nativePath ? ' • Zero-copy instant' : ''} • <span style="color:${item.mode === 'media' ? '#34d399' : '#94a3b8'};font-weight:600;">${item.mode === 'media' ? '▶ Playable Media' : '📄 Document'}</span></div>
        </div>
        <button type="button" class="tsb-sfb-icon-btn tsb-sfb-row-menu" title="Toggle Playable Media / Document">⋮</button>
        <button type="button" class="tsb-sfb-icon-btn tsb-sfb-row-del" title="Remove">✕</button>
      `;
      row.querySelector('.tsb-sfb-row-del').addEventListener('click', () => {
        __tsbSfbItems.splice(idx, 1);
        renderSendFilesBox();
      });
      row.querySelector('.tsb-sfb-row-menu').addEventListener('click', () => {
        item.mode = (item.mode === 'media') ? 'document' : 'media';
        showTgToast(`${item.name}: ${item.mode === 'media' ? 'Media' : 'File'}`);
        renderSendFilesBox();
      });
      list.appendChild(row);
    });
    bg.classList.add('open');
  }

  // Append files to the VERY BOTTOM of SendFilesBox (Requirement 3B!)
  window.__tsbAppendToSendFilesBox = function(entries) {
    const arr = Array.from(entries || []).filter(Boolean);
    if (!arr.length) return;
    const wasEmpty = (__tsbSfbItems.length === 0);
    if (wasEmpty) captureSfbReplyContext();
    arr.forEach(raw => {
      __tsbSfbSeq += 1;
      const isNative = !!(raw && raw.path && !raw.slice);
      const name = isNative ? (raw.name || raw.path.split(/[\\/]/).pop()) : raw.name;
      const size = isNative ? Number(raw.size || 0) : Number(raw.size || 0);
      const entry = {
        id: 'sfb_' + __tsbSfbSeq,
        name,
        size,
        file: isNative ? null : raw,
        nativePath: isNative ? String(raw.path) : '',
        mode: isPlayableMediaFilename(name) ? 'media' : 'document',
        thumbUrl: ''
      };
      // ALWAYS push to bottom of queue!
      __tsbSfbItems.push(entry);
      if (!isNative && raw && /^image\//i.test(raw.type || '')) {
        try { entry.thumbUrl = URL.createObjectURL(raw); } catch (_) {}
      }
    });
    renderSendFilesBox();
    const list = document.getElementById('tsb-sfb-list');
    if (list) list.scrollTop = list.scrollHeight;
  };

  let __tsbPendingDropFiles = null;
  let __tsbPendingDropTimer = null;

  window.__tsbHandleUnifiedFileDrop = function(files) {
    if (!files || !files.length) return;
    if (window.chrome && window.chrome.webview && typeof window.chrome.webview.postMessageWithAdditionalObjects === 'function') {
      __tsbPendingDropFiles = files;
      if (__tsbPendingDropTimer) clearTimeout(__tsbPendingDropTimer);
      __tsbPendingDropTimer = setTimeout(() => {
        if (__tsbPendingDropFiles && __tsbPendingDropFiles.length) {
          const fb = __tsbPendingDropFiles;
          __tsbPendingDropFiles = null;
          window.__tsbAppendToSendFilesBox(fb);
        }
      }, 400);
      try {
        window.chrome.webview.postMessageWithAdditionalObjects({ type: 'tsb_drop_files' }, files);
        return;
      } catch (_) {
        clearTimeout(__tsbPendingDropTimer);
        __tsbPendingDropFiles = null;
      }
    }
    window.__tsbAppendToSendFilesBox(files);
  };

  // Called directly from C++ WebView2 ICoreWebView2File drag-drop handler!
  window.__tsbOnNativeDroppedPaths = function(filesArr) {
    if (__tsbPendingDropTimer) { clearTimeout(__tsbPendingDropTimer); __tsbPendingDropTimer = null; }
    __tsbPendingDropFiles = null;
    if (!Array.isArray(filesArr) || !filesArr.length) return;
    window.__tsbAppendToSendFilesBox(filesArr);
  };

  window.__tsbOnNativeDropFallback = function() {
    if (__tsbPendingDropTimer) { clearTimeout(__tsbPendingDropTimer); __tsbPendingDropTimer = null; }
    if (__tsbPendingDropFiles && __tsbPendingDropFiles.length) {
      const fb = __tsbPendingDropFiles;
      __tsbPendingDropFiles = null;
      window.__tsbAppendToSendFilesBox(fb);
    }
  };

  async function triggerNativeOrBrowserFilePick(forAdd) {
    try {
      const r = await _origFetch('/api/native/pick-files', { method: 'POST' });
      if (r.ok) {
        const j = await r.json();
        if (j && j.native) {
          if (Array.isArray(j.files) && j.files.length) {
            window.__tsbAppendToSendFilesBox(j.files);
          }
          return;
        }
      }
    } catch (_) {}
    let inp = document.getElementById('tsb-sfb-hidden-file');
    if (!inp) {
      inp = document.createElement('input');
      inp.type = 'file';
      inp.multiple = true;
      inp.id = 'tsb-sfb-hidden-file';
      inp.style.display = 'none';
      document.body.appendChild(inp);
      inp.addEventListener('change', () => {
        if (inp.files && inp.files.length) window.__tsbAppendToSendFilesBox(Array.from(inp.files));
        inp.value = '';
      });
    }
    inp.click();
  }

  async function commitSendFilesBox() {
    const items = __tsbSfbItems.slice();
    const caption = (document.getElementById('tsb-sfb-caption')?.value || '').trim();
    const groupChecked = !!document.getElementById('tsb-sfb-group')?.checked;
    const chatId = Number(__tsbSfbReplyCtx.chatId || getActiveChatId() || 0);
    const replyTo = Number(__tsbSfbReplyCtx.replyToId || 0);
    const editMsgId = Number(__tsbSfbReplyCtx.editMessageId || 0);
    const editCapModified = !!__tsbSfbReplyCtx.editCaptionModified;
    const editOrigEntities = Array.isArray(__tsbSfbReplyCtx.editEntities) ? __tsbSfbReplyCtx.editEntities : [];
    let replyToCaption = '';
    if (replyTo > 0) {
      const rMsg = (tgMasterItems || []).find(m => Number(m.message_id) === replyTo);
      if (rMsg) replyToCaption = String(rMsg.text || rMsg.file_name || '').trim();
      if (!replyToCaption && __tsbSfbReplyCtx.replyToLabel) replyToCaption = String(__tsbSfbReplyCtx.replyToLabel).trim();
    }
    closeSendFilesBox();
    if (!items.length || !chatId) return;
    if (document.getElementById('tsb-sfb-caption')) document.getElementById('tsb-sfb-caption').value = '';
    if (replyTo > 0) {
      if (__tsbMainComposeMode && __tsbMainComposeMode.mode === 'reply') clearMainComposeMode(true);
      if (typeof __tsbCommentThreadInfo !== 'undefined' && __tsbCommentThreadInfo.reply_to_id > 0) {
        __tsbCommentThreadInfo.reply_to_id = 0;
        __tsbCommentThreadInfo.reply_to_label = '';
      }
    }

    // Issue #11: In Edit Mode, replace the edited message's media in-place via /api/channel-browser/edit-media
    if (editMsgId > 0 && items.length > 0) {
      const first = items[0];
      if (!first.nativePath) {
        showTgToast('⚠ Drag & drop or pick a local file from disk to replace message media');
        return;
      }
      if (__tsbMainComposeMode && __tsbMainComposeMode.mode === 'edit') clearMainComposeMode(true);
      try {
        const r = await _origFetch('/api/channel-browser/edit-media', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            chat_id: chatId,
            message_id: editMsgId,
            file_path: first.nativePath,
            caption: caption,
            entities: editCapModified ? [] : editOrigEntities,
            preserve_existing_caption: !editCapModified,
            send_mode: first.mode || 'document'
          })
        });
        const d = await r.json().catch(() => ({}));
        if (r.ok && d.ok) {
          if (d.queued) {
            showTgToast(`⏳ Uploading replacement for Message #${editMsgId} — track progress in Upload Queue`, 4500);
            if (typeof pollUploadQueue === 'function') pollUploadQueue();
          } else {
            showTgToast(`✓ Replaced attachment on Message #${editMsgId}`);
            if (typeof triggerSilentFeedRefresh === 'function') triggerSilentFeedRefresh();
          }
        } else {
          showTgToast('⚠ Replace attachment failed: ' + (d.error || 'Unknown error'), 7000);
        }
      } catch (err) {
        showTgToast('⚠ Replace attachment error: ' + String(err), 7000);
      }
      return;
    }

    const nativeItems = items.filter(it => !!it.nativePath);
    const browserItems = items.filter(it => !it.nativePath && !!it.file);

    // Point 4 & 5: Send native grouped items as atomic Telegram album(s) via /upload-album!
    if (nativeItems.length) {
      if (groupChecked && nativeItems.length >= 2) {
        const payloadItems = nativeItems.map((it, idx) => ({
          file_path: it.nativePath,
          file_name: it.name,
          caption: (idx === nativeItems.length - 1 && !browserItems.length) ? caption : '',
          send_mode: it.mode
        }));
        _origFetch('/api/channel-browser/upload-album', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            chat_id: chatId,
            reply_to: replyTo,
            reply_to_message_id: replyTo,
            reply_to_caption: replyToCaption,
            items: payloadItems
          })
        }).then(async r => {
          if (r.ok) { pollUploadQueue(); return; }
          let msg = 'HTTP ' + r.status;
          try { const j = await r.json(); if (j && j.error) msg = j.error; } catch (_) {}
          if (typeof showTgToast === 'function') showTgToast('Upload rejected: ' + msg);
          console.error('[TSB] upload rejected:', msg);
        }).catch(err => {
          if (typeof showTgToast === 'function') showTgToast('Upload request failed: ' + (err?.message || err));
          console.error('[TSB] upload fetch error:', err);
        });
      } else {
        const batchGid = 'batch_' + Date.now() + '_' + Math.floor(Math.random() * 10000);
        for (let i = 0; i < nativeItems.length; i++) {
          const it = nativeItems[i];
          const cap = (i === nativeItems.length - 1 && !browserItems.length) ? caption : '';
          _origFetch('/api/channel-browser/upload-local', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
              chat_id: chatId,
              file_path: it.nativePath,
              file_name: it.name,
              caption: cap,
              send_mode: it.mode,
              reply_to: replyTo,
              reply_to_message_id: replyTo,
              reply_to_caption: replyToCaption,
              group_id: batchGid,
              group_index: i,
              group_total: nativeItems.length
            })
          }).then(async r => {
          if (r.ok) { pollUploadQueue(); return; }
          let msg = 'HTTP ' + r.status;
          try { const j = await r.json(); if (j && j.error) msg = j.error; } catch (_) {}
          if (typeof showTgToast === 'function') showTgToast('Upload rejected: ' + msg);
          console.error('[TSB] upload rejected:', msg);
        }).catch(err => {
          if (typeof showTgToast === 'function') showTgToast('Upload request failed: ' + (err?.message || err));
          console.error('[TSB] upload fetch error:', err);
        });
        }
      }
    }

    // Browser-fallback File objects (non-WebView2 / Linux preview)
    if (browserItems.length && typeof window.__tsbEnqueueLocalUploads === 'function') {
      const useGroup = (groupChecked && browserItems.length >= 2);
      const bGid = useGroup ? ('bgrp_' + Date.now() + '_' + Math.floor(Math.random() * 1000)) : '';
      const hasDoc = browserItems.some(b => b.mode !== 'media');
      const hasMedia = browserItems.some(b => b.mode === 'media');
      const forceDoc = useGroup && hasDoc && hasMedia;
      browserItems.forEach((bf, idx) => {
        window.__tsbEnqueueLocalUploads([bf.file], {
          chatId,
          replyToId: replyTo,
          sendMode: forceDoc ? 'document' : bf.mode,
          caption: (idx === browserItems.length - 1) ? caption : '',
          groupId: bGid,
          groupIndex: useGroup ? idx : 0,
          groupTotal: useGroup ? browserItems.length : 0
        });
      });
    }
  }

  // Intercept drag-and-drop into WebView2 -> SendFilesBox (zero-copy when in WebView2!)
  document.addEventListener('dragover', (e) => {
    if (e.dataTransfer && Array.from(e.dataTransfer.types || []).includes('Files')) {
      e.preventDefault();
      if (window.__tsbIsBlockingModalOpen && window.__tsbIsBlockingModalOpen()) {
        try { e.dataTransfer.dropEffect = 'none'; } catch (_) {}
      }
    }
  }, true);
  document.addEventListener('drop', (e) => {
    if (!e.dataTransfer || !e.dataTransfer.files || !e.dataTransfer.files.length) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    if (window.__tsbIsBlockingModalOpen && window.__tsbIsBlockingModalOpen()) return;
    window.__tsbHandleUnifiedFileDrop(Array.from(e.dataTransfer.files));
  }, true);

  // Wire paperclip attach button to native zero-copy picker -> SendFilesBox
  document.addEventListener('click', (e) => {
    const attach = e.target?.closest?.('#tsb-main-attach-btn, .composer-attach-btn');
    if (!attach) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    triggerNativeOrBrowserFilePick(false);
  }, true);

  // =========================================================================
  // 24. v4.21.0 1:1 Telegram 2-Column Layout Overhaul (Boxes 1–8 + Special
  //     Messages + Hamburger Drawer + Optional Theme/Wallpaper)
  // =========================================================================
  let __tsbSpecialMessages = [];
  try {
    const saved = JSON.parse(localStorage.getItem('tsb_special_messages') || '[]');
    if (Array.isArray(saved)) __tsbSpecialMessages = saved;
  } catch (_) {}

  window.__tsbApplyThemeAndSpecials = function(rt) {
    if (!rt) return;
    if (rt.theme_accent) document.documentElement.style.setProperty('--tsb-accent', rt.theme_accent);
    if (rt.chat_bg_url && rt.chat_bg_url.trim()) {
      document.documentElement.style.setProperty('--tsb-chat-bg', `url("${rt.chat_bg_url.replace(/"/g, '\\"')}")`);
    } else {
      document.documentElement.style.setProperty('--tsb-chat-bg', 'none');
    }
    if (Array.isArray(rt.special_messages)) {
      __tsbSpecialMessages = rt.special_messages;
      try { localStorage.setItem('tsb_special_messages', JSON.stringify(__tsbSpecialMessages)); } catch (_) {}
      renderSpecialMessagesList();
    }
  };

  function persistSpecialMessages() {
    try { localStorage.setItem('tsb_special_messages', JSON.stringify(__tsbSpecialMessages)); } catch (_) {}
    _origFetch('/api/config/all-settings', {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ runtime: { special_messages: __tsbSpecialMessages } })
    }).catch(() => {});
  }

  function hydrateSpecialMessagesFromCache(itemsArr) {
    if (!Array.isArray(itemsArr) || !itemsArr.length || !__tsbSpecialMessages.length) return;
    let changed = false;
    for (const sp of __tsbSpecialMessages) {
      const match = itemsArr.find(it => it && Number(it.message_id) === Number(sp.message_id) && (!it.chat_id || Number(it.chat_id) === Number(sp.chat_id)));
      if (!match) continue;
      if (match.rich_message && !sp.rich_message) {
        sp.rich_message = match.rich_message;
        changed = true;
      }
      if (Array.isArray(match.entities) && match.entities.length && (!Array.isArray(sp.entities) || !sp.entities.length)) {
        sp.entities = match.entities;
        changed = true;
      }
      if (match.text && match.text !== sp.text) {
        sp.text = match.text;
        changed = true;
      }
    }
    if (changed) {
      persistSpecialMessages();
      renderSpecialMessagesList();
    }
  }

  // Silently upgrade any legacy plain-text Special Messages (e.g. pinned before v4.26.0) on startup
  let __tsbSpecHydrateRequested = new Set();
  function autoUpgradeLegacySpecialMessages() {
    (__tsbSpecialMessages || []).forEach(sp => {
      if (!sp || !sp.chat_id || !sp.message_id || sp.rich_message) return;
      const k = `${sp.chat_id}:${sp.message_id}`;
      if (__tsbSpecHydrateRequested.has(k)) return;
      __tsbSpecHydrateRequested.add(k);
      _origFetch(`/api/channel-browser/around?chat_id=${encodeURIComponent(sp.chat_id)}&message_id=${encodeURIComponent(sp.message_id)}&limit=5`)
        .then(r => r.ok ? r.json() : null)
        .then(arr => { if (Array.isArray(arr)) hydrateSpecialMessagesFromCache(arr); })
        .catch(() => {});
    });
  }
  setTimeout(autoUpgradeLegacySpecialMessages, 1800);

  window.__tsbPinSpecialMessage = function(it) {
    if (!it || !it.message_id) return;
    const chatId = Number(it.chat_id || getActiveChatId() || 0);
    const mid = Number(it.message_id);
    const existing = __tsbSpecialMessages.find(x => Number(x.chat_id) === chatId && Number(x.message_id) === mid);
    if (!existing) {
      __tsbSpecialMessages.unshift({
        chat_id: chatId,
        chat_title: getActiveChannelTitle() || String(chatId),
        message_id: mid,
        text: it.text || it.caption || it.file_name || '',
        entities: Array.isArray(it.entities) ? it.entities : [],
        rich_message: it.rich_message || null
      });
      persistSpecialMessages();
      renderSpecialMessagesList();
      showTgToast('Pinned to Sidebar Special Messages');
    } else {
      existing.text = it.text || it.caption || it.file_name || existing.text || '';
      if (Array.isArray(it.entities)) existing.entities = it.entities;
      if (it.rich_message) existing.rich_message = it.rich_message;
      persistSpecialMessages();
      renderSpecialMessagesList();
      showTgToast('Updated Special Message formatting');
    }
  };

  function forceSwitchChatAndRun(targetChatId, onReady) {
    const sel = document.getElementById('channel-select');
    if (!sel) return;
    const targetStr = String(targetChatId);
    const same = String(sel.value) === targetStr;
    if (!same) {
      const opt = Array.from(sel.options).find(o => String(o.value) === targetStr || String(o.value).replace(/^-100/, '') === targetStr.replace(/^-100/, ''));
      if (opt) {
        sel.value = opt.value;
        sel.dispatchEvent(new Event('change', { bubbles: true }));
        syncBox8ChatsList();
        syncBox3And5Header();
      }
    }
    setTimeout(onReady, same ? 40 : 450);
  }

  function renderSpecialMessagesList() {
    const list = document.getElementById('tsb-box8-special-list');
    const cnt = document.getElementById('tsb-spec-count');
    if (cnt) cnt.textContent = String(__tsbSpecialMessages.length);
    if (!list) return;
    list.innerHTML = '';
    if (!__tsbSpecialMessages.length) {
      list.innerHTML = '<div style="font-size:11.5px;color:#64748b;padding:8px 4px;">Right-click any message → Pin to Sidebar</div>';
      return;
    }
    __tsbSpecialMessages.forEach((sp, idx) => {
      const card = document.createElement('div');
      card.className = 'tsb-spec-card';
      const hasRich = !!(sp.rich_message && Array.isArray(sp.rich_message.blocks) && sp.rich_message.blocks.length > 0);
      const bodyHtml = hasRich
        ? renderTelegramPageBlocks(sp.rich_message.blocks)
        : (sp.text ? formatTelegramText(sp.text, sp.entities || []) : '');
      card.innerHTML = `
        <div class="tsb-spec-card-top">
          <span class="tsb-spec-chan" title="${escHtml(sp.chat_title || '')}">${escHtml(sp.chat_title || ('Chat ' + sp.chat_id))}</span>
          <button type="button" class="tsb-spec-act tsb-spec-goto" title="Go to message">
            <svg viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2"><path d="M9 14l6-6m0 0h-5m5 0v5"/><rect x="3" y="3" width="18" height="18" rx="3"/></svg>
          </button>
          <button type="button" class="tsb-spec-act tsb-spec-del" title="Remove">✕</button>
        </div>
        <div class="tsb-spec-body">${bodyHtml}</div>
      `;
      // Go to message icon -> forcefully switch chat & scroll/highlight that exact message!
      card.querySelector('.tsb-spec-goto').addEventListener('click', (e) => {
        e.stopPropagation();
        forceSwitchChatAndRun(sp.chat_id, () => {
          if (typeof window.__tsbJumpToMessageInstant === 'function') {
            window.__tsbJumpToMessageInstant(sp.chat_id, sp.message_id);
          }
        });
      });
      // Clicking any #tag inside Special Message -> forcefully switch chat & search that tag inside that chat!
      card.querySelectorAll('.tg-hashtag').forEach(tagEl => {
        tagEl.addEventListener('click', (e) => {
          e.preventDefault();
          e.stopPropagation();
          const tag = tagEl.getAttribute('data-tag') || tagEl.textContent.trim();
          forceSwitchChatAndRun(sp.chat_id, () => {
            if (typeof window.__tsbTriggerTelegramSearch === 'function') {
              window.__tsbTriggerTelegramSearch(tag);
            }
          });
        });
      });
      card.querySelector('.tsb-spec-del').addEventListener('click', (e) => {
        e.stopPropagation();
        __tsbSpecialMessages.splice(idx, 1);
        persistSpecialMessages();
        renderSpecialMessagesList();
      });
      list.appendChild(card);
    });
  }

  window.__tsbChannelsMeta = window.__tsbChannelsMeta || {};
  function fmtDialogDate(unixSec) {
    if (!unixSec) return '';
    const d = new Date(unixSec * 1000);
    const now = new Date();
    if (d.toDateString() === now.toDateString()) {
      return d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', hour12: false });
    }
    return `${d.getMonth() + 1}/${d.getDate()}/${d.getFullYear()}`;
  }

  async function refreshChannelsMetadata() {
    try {
      const r = await _origFetch('/api/channel-browser/channels');
      if (!r.ok) return;
      const arr = await r.json();
      if (Array.isArray(arr)) {
        arr.forEach(ch => {
          if (ch && ch.chat_id != null) {
            window.__tsbChannelsMeta[String(ch.chat_id)] = ch;
            if (ch.td_chat_id != null) window.__tsbChannelsMeta[String(ch.td_chat_id)] = ch;
          }
        });
        syncBox8ChatsList();
        syncBox3And5Header();
      }
    } catch (_) {}
  }

  async function refreshPinnedMessageBar(chatId) {
    const bar = document.getElementById('tsb-pinned-bar');
    if (!bar) return;
    if (!chatId) { bar.classList.remove('visible'); return; }
    const _now = Date.now();
    if (window.__tsbLastPinnedFetch && window.__tsbLastPinnedFetch.chatId === String(chatId) && (_now - window.__tsbLastPinnedFetch.ts) < 1500) {
      return;
    }
    window.__tsbLastPinnedFetch = { chatId: String(chatId), ts: _now };
    let pin = null;
    try {
      const r = await _origFetch(`/api/channel-browser/pinned?chat_id=${encodeURIComponent(chatId)}`);
      if (r.ok) {
        const d = await r.json();
        if (d && d.has_pinned) pin = d;
      }
    } catch (_) {}
    if (!pin && typeof tgMasterItems !== 'undefined' && Array.isArray(tgMasterItems)) {
      const localPin = tgMasterItems.find(m => m && m.is_pinned);
      if (localPin) {
        pin = { has_pinned: true, message_id: localPin.message_id, chat_id: localPin.chat_id, text: localPin.text || localPin.file_name || ('Pinned #' + localPin.message_id) };
      }
    }
    if (pin && pin.has_pinned) {
      bar.dataset.pinMsgId = String(pin.message_id || '');
      const txtEl = bar.querySelector('.tsb-pin-text');
      if (txtEl) {
        const tblBadge = pin.has_table ? '<span class="tg-pin-table-ico" title="Table">⊞</span>' : '';
        if (pin.rich_caption && typeof pin.rich_caption === 'object') {
          txtEl.innerHTML = renderTelegramRichText(pin.rich_caption) + tblBadge;
        } else if (pin.text && Array.isArray(pin.entities) && pin.entities.length && typeof formatTelegramText === 'function') {
          txtEl.innerHTML = formatTelegramText(pin.text, pin.entities) + tblBadge;
        } else {
          txtEl.innerHTML = escHtml(pin.text || ('Message #' + pin.message_id)) + tblBadge;
        }
      }
      bar.classList.add('visible');
    } else {
      bar.classList.remove('visible');
    }
  }
  window.__tsbRefreshPinnedBar = refreshPinnedMessageBar;

  function syncBox8ChatsList() {
    const sel = document.getElementById('channel-select');
    const host = document.getElementById('tsb-box8-chats');
    const scopeSel = document.getElementById('tsb-box7-scope');
    if (!sel || !host) return;
    const opts = Array.from(sel.options).filter(o => o.value);
    const activeVal = sel.value;

    if (scopeSel) {
      const prev = scopeSel.value || 'current';
      scopeSel.innerHTML = '<option value="current">Filter: Current Chat</option><option value="all">Filter: All Chats</option>';
      opts.forEach(o => {
        const op = document.createElement('option');
        op.value = o.value;
        op.textContent = 'Chat: ' + o.textContent.trim();
        scopeSel.appendChild(op);
      });
      scopeSel.value = Array.from(scopeSel.options).some(o => o.value === prev) ? prev : 'current';
    }

    host.innerHTML = '';
    const palette = ['#2563eb', '#7c3aed', '#0d9488', '#d97706', '#db2777', '#4f46e5'];
    opts.forEach((opt, idx) => {
      const cid = opt.value;
      const meta = window.__tsbChannelsMeta[String(cid)] || {};
      const title = opt.textContent.trim();
      const initials = title.split(/\s+/).map(w => w[0] || '').join('').slice(0, 2).toUpperCase() || '#';
      const typeIco = meta.broadcast ? '📢' : (meta.megagroup || meta.chat_type === 'group' ? '👥' : '');
      const dateStr = fmtDialogDate(meta.last_message_date);
      const ticksHtml = meta.last_message_outgoing ? `<span class="tsb-dlg-ticks">${meta.last_message_read ? '✓✓' : '✓'}</span>` : '';
      const preview = meta.last_message_preview || (meta.broadcast ? 'Channel' : (meta.megagroup ? 'Group' : 'Chat'));
      const unread = Number(meta.unread_count || 0);
      const photoUrl = `/api/channel-browser/chat-photo/${encodeURIComponent(cid)}`;

      const row = document.createElement('div');
      row.className = 'tsb-dlg-row' + (cid === activeVal ? ' active' : '');
      row.dataset.chatId = cid;
      row.innerHTML = `
        <span class="tsb-dlg-drag" title="Drag to reorder chat">⋮⋮</span>
        <div class="tsb-dlg-av" style="background:${palette[idx % palette.length]}">
          <span>${escHtml(initials)}</span>
          ${meta.has_photo !== false ? `<img src="${photoUrl}" alt="" loading="lazy" onerror="this.remove()" style="position:absolute;inset:0;">` : ''}
        </div>
        <div class="tsb-dlg-meta">
          <div class="tsb-dlg-top">
            <div class="tsb-dlg-title-wrap">
              ${typeIco ? `<span class="tsb-dlg-type-ico">${typeIco}</span>` : ''}
              <div class="tsb-dlg-title">${escHtml(title)}</div>
            </div>
            ${dateStr ? `<div class="tsb-dlg-date">${ticksHtml}${escHtml(dateStr)}</div>` : ''}
          </div>
          <div class="tsb-dlg-bot">
            <div class="tsb-dlg-preview">${escHtml(preview)}</div>
            ${unread > 0 ? `<span class="tsb-dlg-unread">${unread}</span>` : ''}
          </div>
        </div>
      `;
      const handle = row.querySelector('.tsb-dlg-drag');
      handle?.addEventListener('pointerdown', (ev) => {
        ev.preventDefault();
        ev.stopPropagation();
        row.classList.add('tsb-dlg-dragging');
        let targetRow = null;
        let insertAfter = false;
        const onMove = (mv) => {
          host.querySelectorAll('.tsb-dlg-row').forEach(r => r.classList.remove('tsb-dlg-drop-above', 'tsb-dlg-drop-below'));
          const rows = Array.from(host.querySelectorAll('.tsb-dlg-row')).filter(r => r !== row);
          targetRow = null;
          for (const r of rows) {
            const rc = r.getBoundingClientRect();
            if (mv.clientY >= rc.top && mv.clientY <= rc.bottom) {
              targetRow = r;
              insertAfter = mv.clientY > (rc.top + rc.height / 2);
              r.classList.add(insertAfter ? 'tsb-dlg-drop-below' : 'tsb-dlg-drop-above');
              break;
            }
          }
        };
        const onUp = () => {
          window.removeEventListener('pointermove', onMove);
          window.removeEventListener('pointerup', onUp);
          row.classList.remove('tsb-dlg-dragging');
          host.querySelectorAll('.tsb-dlg-row').forEach(r => r.classList.remove('tsb-dlg-drop-above', 'tsb-dlg-drop-below'));
          if (targetRow && targetRow !== row) {
            if (insertAfter) targetRow.after(row);
            else targetRow.before(row);
            const newOrder = Array.from(host.querySelectorAll('.tsb-dlg-row')).map(r => String(r.dataset.chatId || '')).filter(Boolean);
            const optMap = new Map(Array.from(sel.options).map(o => [String(o.value), o]));
            const curVal = sel.value;
            newOrder.forEach(id => { const o = optMap.get(id); if (o) sel.appendChild(o); });
            sel.value = curVal;
            _origFetch('/api/config/all-settings', {
              method: 'PUT',
              headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify({ runtime: { channel_order: newOrder } })
            }).catch(() => {});
          }
        };
        window.addEventListener('pointermove', onMove);
        window.addEventListener('pointerup', onUp);
      });

      row.addEventListener('click', (ev) => {
        if (ev.target.closest('.tsb-dlg-drag')) return;
        const feedEl = document.getElementById('channel-items');
        if (feedEl) feedEl.dataset.tsbUserScrolledUp = '';
        sel.value = cid;
        sel.dispatchEvent(new Event('change', { bubbles: true }));
        syncBox8ChatsList();
        syncBox3And5Header();
        refreshPinnedMessageBar(cid);
      });
      host.appendChild(row);
    });
  }

  function syncBox3And5Header() {
    const tEl = document.getElementById('tsb-box3-title');
    const subEl = document.getElementById('tsb-box3-sub');
    const sEl = document.getElementById('tsb-box5-status');
    const sel = document.getElementById('channel-select');
    const cid = sel ? sel.value : '';
    const meta = (cid && window.__tsbChannelsMeta[String(cid)]) || {};
    if (tEl) tEl.textContent = getActiveChannelTitle() || 'Select a Channel';
    if (subEl) {
      const cnt = Number(meta.member_count || 0);
      if (cnt > 0) {
        subEl.textContent = meta.broadcast ? `${cnt} subscriber${cnt === 1 ? '' : 's'}` : `${cnt} member${cnt === 1 ? '' : 's'}`;
        subEl.style.display = 'block';
      } else {
        subEl.style.display = 'none';
      }
    }
    const discBtn = document.getElementById('tsb-hdr-disc-btn');
    if (discBtn) discBtn.style.display = meta.linked_chat_id ? 'inline-flex' : 'none';
    const legacyStatus = document.getElementById('channel-status-line') || document.getElementById('channel-status') || document.querySelector('.channel-count-line');
    if (sEl) {
      const txt = legacyStatus ? legacyStatus.textContent.trim() : '';
      if (txt) {
        sEl.textContent = txt;
      } else if (typeof tgMasterItems !== 'undefined') {
        sEl.textContent = `Loaded ${tgMasterItems.length} message(s), showing ${(tgVisibleItems || tgMasterItems).length}.`;
      }
    }
  }

  function openTelegramDrawer() {
    ensureTelegramDrawer();
    document.getElementById('tsb-tg-drawer-backdrop')?.classList.add('open');
    document.getElementById('tsb-tg-drawer')?.classList.add('open');
  }

  function detectActiveSection() {
    const ch = document.getElementById('page-channel') || document.getElementById('view-channel-browser') || document.querySelector('#channel-shell')?.parentElement;
    if (ch && (ch.classList.contains('active') || getComputedStyle(ch).display !== 'none')) return 'channels';
    const st = document.getElementById('page-settings') || document.getElementById('view-settings');
    if (st && (st.classList.contains('active') || getComputedStyle(st).display !== 'none')) return 'settings';
    return 'dashboard';
  }

  function syncSubpageTopbar(explicitNav) {
    const nav = explicitNav || detectActiveSection();
    const topbar = document.getElementById('tsb-subpage-topbar');
    const titleEl = document.getElementById('tsb-subpage-title');
    const shell = document.getElementById('tsb-tg-shell');
    const dr = document.getElementById('tsb-tg-drawer');
    if (dr) {
      dr.querySelectorAll('.tsb-tg-drawer-item').forEach(b => b.classList.toggle('active', b.dataset.nav === nav));
    }
    if (shell) shell.style.display = (nav === 'channels') ? 'flex' : 'none';
    if (topbar) {
      topbar.classList.toggle('visible', nav !== 'channels');
      if (titleEl) titleEl.textContent = nav === 'settings' ? 'Settings' : 'Dashboard';
    }
    document.body.classList.add('tsb-tg-v421');
  }

  function navigateViaTelegramDrawer(nav) {
    const origNav = Array.from(document.querySelectorAll('.sidebar .nav-item, .sidebar button, nav button, nav a, [data-page], [data-view]')).find(el => {
      if (el.closest('#tsb-tg-drawer') || el.closest('#tsb-subpage-topbar')) return false;
      const t = (el.textContent || '').trim().toLowerCase();
      const dp = (el.dataset.page || el.dataset.view || '').toLowerCase();
      if (nav === 'dashboard') return dp === 'dashboard' || t.includes('dashboard');
      if (nav === 'channels') return dp.includes('channel') || t.includes('items list');
      return dp === 'settings' || t.includes('settings');
    });
    if (origNav) origNav.click();
    syncSubpageTopbar(nav);
    if (nav === 'channels') {
      setTimeout(() => { syncBox8ChatsList(); syncBox3And5Header(); }, 50);
    }
  }

  function ensureGlobalSubpageTopbar() {
    if (document.getElementById('tsb-subpage-topbar')) return;
    const host = document.querySelector('.main-content') || document.querySelector('main') || document.body;
    const bar = document.createElement('div');
    bar.id = 'tsb-subpage-topbar';
    bar.innerHTML = `
      <div class="tsb-subpage-left">
        <button type="button" id="tsb-global-menu-btn" title="Menu (Dashboard / Items List / Settings)">☰</button>
        <div id="tsb-subpage-title">Dashboard</div>
      </div>
      <button type="button" id="tsb-subpage-back-chats">💬 Items List (Chats)</button>
    `;
    host.insertBefore(bar, host.firstChild);
    bar.querySelector('#tsb-global-menu-btn').addEventListener('click', openTelegramDrawer);
    bar.querySelector('#tsb-subpage-back-chats').addEventListener('click', () => navigateViaTelegramDrawer('channels'));
  }

  function ensureTelegramDrawer() {
    ensureGlobalSubpageTopbar();
    if (document.getElementById('tsb-tg-drawer')) return;
    const bd = document.createElement('div');
    bd.id = 'tsb-tg-drawer-backdrop';
    const dr = document.createElement('div');
    dr.id = 'tsb-tg-drawer';
    dr.innerHTML = `
      <div class="tsb-tg-drawer-hdr">
        <div class="tsb-tg-drawer-brand">TeleStream <span>Bot</span></div>
        <button type="button" class="tsb-sfb-icon-btn" id="tsb-tg-drawer-close">✕</button>
      </div>
      <button type="button" class="tsb-tg-drawer-item" data-nav="dashboard">📊 Dashboard</button>
      <button type="button" class="tsb-tg-drawer-item" data-nav="channels">💬 Item List</button>
      <button type="button" class="tsb-tg-drawer-item" data-nav="settings">⚙️ Settings</button>
    `;
    document.body.appendChild(bd);
    document.body.appendChild(dr);
    const closeDr = () => { bd.classList.remove('open'); dr.classList.remove('open'); };
    bd.addEventListener('click', closeDr);
    dr.querySelector('#tsb-tg-drawer-close').addEventListener('click', closeDr);
    dr.querySelectorAll('.tsb-tg-drawer-item').forEach(btn => {
      btn.addEventListener('click', () => {
        const nav = btn.dataset.nav;
        closeDr();
        navigateViaTelegramDrawer(nav);
      });
    });
  }

  function mountTelegramV421Layout() {
    const channelPage = document.getElementById('page-channel') || document.getElementById('view-channel-browser') || document.querySelector('#channel-shell')?.parentElement;
    const feed = document.getElementById('channel-items');
    const composer = document.querySelector('.telegram-composer');
    if (!channelPage || !feed || document.getElementById('tsb-tg-shell')) return;

    ensureTelegramDrawer();
    document.body.classList.add('tsb-tg-v421');

    const shell = document.createElement('div');
    shell.id = 'tsb-tg-shell';
    shell.innerHTML = `
      <aside id="tsb-tg-left-pane">
        <div id="tsb-box7-wrap">
          <div class="tsb-box7-row">
            <button type="button" id="tsb-tg-menu-btn" title="Menu (Dashboard / Items List / Settings)">☰</button>
            <button type="button" id="tsb-box7-case" title="Case-sensitive search (A/a)">A/a</button>
            <div id="tsb-box7-type-wrap">
              <button type="button" id="tsb-box7-type-btn" title="Filter items by type (All / Media / Text-only)" aria-haspopup="true" aria-expanded="false">All ▾</button>
              <div id="tsb-box7-type-menu" role="menu">
                <button type="button" class="tsb-type-opt active" data-type="all"><span>All</span><span class="tsb-type-cnt" id="tsb-cnt-all">0</span></button>
                <button type="button" class="tsb-type-opt" data-type="media"><span>Media</span><span class="tsb-type-cnt" id="tsb-cnt-media">0</span></button>
                <button type="button" class="tsb-type-opt" data-type="text"><span>Text-only</span><span class="tsb-type-cnt" id="tsb-cnt-text">0</span></button>
                <div class="tsb-type-subwrap" id="tsb-type-subwrap" style="display:none;">
                  <button type="button" class="tsb-type-subchip active" data-sub="all">All Media</button>
                  <button type="button" class="tsb-type-subchip" data-sub="video">Videos</button>
                  <button type="button" class="tsb-type-subchip" data-sub="photo">Photos</button>
                  <button type="button" class="tsb-type-subchip" data-sub="document">Docs</button>
                  <button type="button" class="tsb-type-subchip" data-sub="audio">Audio</button>
                </div>
              </div>
            </div>
            <div class="tsb-box7-searchbox">
              <svg viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="#8ea6cb" stroke-width="2"><circle cx="11" cy="11" r="7"/><path d="M21 21l-4.35-4.35"/></svg>
              <input type="text" id="tsb-box7-input" placeholder="Search... (use ; to add queries)">
              <button type="button" id="tsb-box7-clear" title="Clear">✕</button>
            </div>
          </div>
          <div class="tsb-box7-filter-row">
            <select id="tsb-box7-scope" title="Filter search by channel/group/chat">
              <option value="current">Filter: Current Chat</option>
              <option value="all">Filter: All Chats</option>
            </select>
          </div>
        </div>
        <div id="tsb-box8-chats"></div>
        <div id="tsb-box8-search-panel">
          <div class="tsb-srch-subhdr">Search messages in</div>
          <div class="tsb-srch-scope-bar">
            <div class="tsb-srch-scope-av" id="tsb-srch-scope-av">💬</div>
            <select id="tsb-box8-search-scope" title="Search scope">
              <option value="current">This Channel</option>
              <option value="all">All Chats</option>
            </select>
            <button type="button" id="tsb-box8-search-close" title="Close search">✕</button>
          </div>
          <div id="tsb-box8-search-count" style="display:none;"></div>
          <div id="tsb-box8-search-results"></div>
        </div>
        <div id="tsb-resizer-h" title="Drag to resize Chats / Special Messages (double-click to reset)"></div>
        <div id="tsb-box8-special-wrap">
          <div class="tsb-spec-hdr">
            <span>📌 Special Messages</span>
            <span id="tsb-spec-count">0</span>
          </div>
          <div id="tsb-box8-special-list"></div>
        </div>
      </aside>
      <div id="tsb-resizer-v" title="Drag to resize sidebar width (double-click to reset)"></div>
      <section id="tsb-tg-right-pane">
        <div id="tsb-tg-chat-hdr">
          <div class="tsb-hdr-left">
            <div class="tsb-box3-stack">
              <div id="tsb-box3-title">TeleStream Bot</div>
              <div id="tsb-box3-sub" style="display:none;"></div>
            </div>
            <div id="tsb-box5-status"></div>
          </div>
          <div class="tsb-hdr-right" id="tsb-tg-hdr-right">
            <button type="button" class="tsb-hdr-ico-btn" id="tsb-hdr-disc-btn" title="Open linked discussion group" style="display:none;">💬</button>
            <button type="button" class="tsb-hdr-ico-btn" id="tsb-hdr-more-btn" title="Refresh chat">⟳</button>
          </div>
          <div id="tsb-tg-sel-bar">
            <button type="button" class="tsb-sel-act-btn forward" id="tsb-sel-fwd-btn">Forward <span id="tsb-sel-fwd-cnt">0</span></button>
            <button type="button" class="tsb-sel-act-btn delete" id="tsb-sel-del-btn">Delete <span id="tsb-sel-del-cnt">0</span></button>
            <button type="button" class="tsb-sel-cancel-btn" id="tsb-sel-cancel-btn">Cancel</button>
          </div>
        </div>
        <div id="tsb-pinned-bar" title="Click to jump to pinned message">
          <div class="tsb-pin-left">
            <div style="min-width:0;flex:1;">
              <div class="tsb-pin-label">Pinned message</div>
              <div class="tsb-pin-text"></div>
            </div>
          </div>
          <button type="button" id="tsb-pin-close" title="Dismiss pinned bar">✕</button>
        </div>
        <button type="button" id="tsb-scroll-bottom-btn" title="Scroll to bottom">↓</button>
      </section>
    `;

    // Hide legacy channel header controls (Box 4 dropdown, old top search, Box 2 status) while keeping DOM elements alive for app.js bindings!
    Array.from(channelPage.children).forEach(ch => {
      if (ch.id !== 'tsb-tg-shell') {
        ch.style.display = 'none';
      }
    });
    channelPage.appendChild(shell);

    const rightPane = shell.querySelector('#tsb-tg-right-pane');
    // Move Upload Queue HUD into right side of chat header
    const uqHud = document.getElementById('tsb-upload-hud');
    if (uqHud) shell.querySelector('#tsb-tg-hdr-right').appendChild(uqHud);

    // Move Area 1 (#channel-items) + Reply/Edit bar + Composer into rightPane
    rightPane.appendChild(feed);
    installMarqueeDrag(feed);
    const ctxBar = document.getElementById('tsb-main-compose-bar');
    if (ctxBar) rightPane.appendChild(ctxBar);
    if (composer) rightPane.appendChild(composer);

    // Wire Hamburger Menu
    shell.querySelector('#tsb-tg-menu-btn').addEventListener('click', () => {
      document.getElementById('tsb-tg-drawer-backdrop')?.classList.add('open');
      document.getElementById('tsb-tg-drawer')?.classList.add('open');
    });

    // Wire Box 7 A/a + Search + Scope Filter
    const caseBtn = shell.querySelector('#tsb-box7-case');
    const sInp = shell.querySelector('#tsb-box7-input');
    const sClr = shell.querySelector('#tsb-box7-clear');
    const scopeSel = shell.querySelector('#tsb-box7-scope');

    caseBtn.addEventListener('click', () => {
      caseBtn.classList.toggle('active');
      const legacyCase = document.getElementById('channel-search-case') || document.querySelector('button[title*="Case"]');
      if (legacyCase) legacyCase.click();
    });

    // v4.31.0 Point 1: Unlimited Scaling for Box 1 (Vertical Resizer) & Box 2 (Horizontal Resizer)
    (function wirePaneResizers() {
      const leftPane = shell.querySelector('#tsb-tg-left-pane');
      const specWrap = shell.querySelector('#tsb-box8-special-wrap');
      const resV = shell.querySelector('#tsb-resizer-v');
      const resH = shell.querySelector('#tsb-resizer-h');
      const emitResizeTrace = (axis, px) => {
        try {
          fetch('/api/ui-event', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
              timestamp: new Date().toISOString(),
              eventType: 'pane_resize',
              page: location.hash || '#channel',
              payload: { axis, px }
            })
          }).catch(() => {});
        } catch (_) {}
      };
      try {
        const rawW = localStorage.getItem('tsb_left_pane_w');
        if (rawW !== null && rawW !== '') {
          const savedW = Number(rawW);
          if (Number.isFinite(savedW) && savedW >= 0 && savedW <= Math.max(0, window.innerWidth - 6)) {
            leftPane.style.width = savedW + 'px';
          }
        }
        const rawH = localStorage.getItem('tsb_special_pane_h');
        if (rawH !== null && rawH !== '') {
          const savedH = Number(rawH);
          if (Number.isFinite(savedH) && savedH >= 0 && savedH <= Math.max(0, window.innerHeight - 6)) {
            specWrap.style.height = savedH + 'px';
          }
        }
      } catch (_) {}

      if (resV && leftPane) {
        resV.addEventListener('dblclick', () => {
          leftPane.style.width = '315px';
          try { localStorage.removeItem('tsb_left_pane_w'); } catch (_) {}
          emitResizeTrace('box1_reset', 315);
        });
        resV.addEventListener('mousedown', (e) => {
          if (e.button !== 0) return;
          e.preventDefault();
          const startX = e.clientX;
          const startW = leftPane.getBoundingClientRect().width;
          resV.classList.add('dragging');
          document.body.classList.add('tsb-resizing-v');
          const onMove = (mv) => {
            const maxW = Math.max(0, window.innerWidth - 6);
            const nextW = Math.max(0, Math.min(maxW, Math.round(startW + (mv.clientX - startX))));
            leftPane.style.width = nextW + 'px';
          };
          const onUp = () => {
            window.removeEventListener('mousemove', onMove);
            window.removeEventListener('mouseup', onUp);
            resV.classList.remove('dragging');
            document.body.classList.remove('tsb-resizing-v');
            const finalW = Math.round(leftPane.getBoundingClientRect().width);
            try { localStorage.setItem('tsb_left_pane_w', String(finalW)); } catch (_) {}
            emitResizeTrace('box1_width', finalW);
          };
          window.addEventListener('mousemove', onMove);
          window.addEventListener('mouseup', onUp);
        });
      }

      if (resH && specWrap && leftPane) {
        resH.addEventListener('dblclick', () => {
          specWrap.style.height = '38%';
          try { localStorage.removeItem('tsb_special_pane_h'); } catch (_) {}
          emitResizeTrace('box2_reset', -1);
        });
        resH.addEventListener('mousedown', (e) => {
          if (e.button !== 0) return;
          e.preventDefault();
          const startY = e.clientY;
          const startH = specWrap.getBoundingClientRect().height;
          const totalH = leftPane.getBoundingClientRect().height;
          resH.classList.add('dragging');
          document.body.classList.add('tsb-resizing-h');
          const onMove = (mv) => {
            const maxH = Math.max(0, Math.round(totalH - 6));
            const nextH = Math.max(0, Math.min(maxH, Math.round(startH - (mv.clientY - startY))));
            specWrap.style.height = nextH + 'px';
          };
          const onUp = () => {
            window.removeEventListener('mousemove', onMove);
            window.removeEventListener('mouseup', onUp);
            resH.classList.remove('dragging');
            document.body.classList.remove('tsb-resizing-h');
            const finalH = Math.round(specWrap.getBoundingClientRect().height);
            try { localStorage.setItem('tsb_special_pane_h', String(finalH)); } catch (_) {}
            emitResizeTrace('box2_height', finalH);
          };
          window.addEventListener('mousemove', onMove);
          window.addEventListener('mouseup', onUp);
        });
      }
    })();

    // v4.30.0 Item 2 (Box 3): Wire Robust Item Filtration Dropdown (All / Media + Sub-types / Text-only)
    (function wireBox3TypeFilter() {
      const btn = shell.querySelector('#tsb-box7-type-btn');
      const menu = shell.querySelector('#tsb-box7-type-menu');
      const subWrap = shell.querySelector('#tsb-type-subwrap');
      if (!btn || !menu) return;

      const labelMap = { all: 'All', media: 'Media', text: 'Text' };
      const subMap = { all: 'Media', video: 'Videos', photo: 'Photos', document: 'Docs', audio: 'Audio' };
      try {
        const savedType = localStorage.getItem('tsb_item_type_filter') || 'all';
        const savedSub = localStorage.getItem('tsb_item_media_sub') || 'all';
        window.__tsbItemTypeFilter = ['all', 'media', 'text'].includes(savedType) ? savedType : 'all';
        window.__tsbItemMediaSubFilter = ['all', 'video', 'photo', 'document', 'audio'].includes(savedSub) ? savedSub : 'all';
      } catch (_) {
        window.__tsbItemTypeFilter = 'all';
        window.__tsbItemMediaSubFilter = 'all';
      }

      function syncBox3FilterUI() {
        const cur = window.__tsbItemTypeFilter || 'all';
        const sub = window.__tsbItemMediaSubFilter || 'all';
        const txt = (cur === 'media' && sub !== 'all') ? subMap[sub] : (labelMap[cur] || 'All');
        btn.textContent = txt + ' ▾';
        btn.classList.toggle('filtered', cur !== 'all');
        menu.querySelectorAll('.tsb-type-opt').forEach(el => {
          el.classList.toggle('active', el.dataset.type === cur);
        });
        if (subWrap) {
          subWrap.style.display = (cur === 'media') ? 'flex' : 'none';
          subWrap.querySelectorAll('.tsb-type-subchip').forEach(ch => {
            ch.classList.toggle('active', ch.dataset.sub === sub);
          });
        }
      }

      window.__tsbSyncBox3FilterCounts = function(items) {
        const arr = Array.isArray(items) ? items : [];
        let cAll = arr.length, cMedia = 0, cText = 0;
        for (const it of arr) {
          const b = classifyFilterBucket(it);
          if (b === 'media') cMedia++;
          else if (b === 'text') cText++;
        }
        const eAll = document.getElementById('tsb-cnt-all');
        const eMed = document.getElementById('tsb-cnt-media');
        const eTxt = document.getElementById('tsb-cnt-text');
        if (eAll) eAll.textContent = String(cAll);
        if (eMed) eMed.textContent = String(cMedia);
        if (eTxt) eTxt.textContent = String(cText);
      };

      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const open = menu.classList.toggle('open');
        btn.setAttribute('aria-expanded', open ? 'true' : 'false');
        if (open) window.__tsbSyncBox3FilterCounts(tgMasterItems);
      });

      menu.querySelectorAll('.tsb-type-opt').forEach(opt => {
        opt.addEventListener('click', (e) => {
          e.stopPropagation();
          const t = opt.dataset.type || 'all';
          window.__tsbItemTypeFilter = t;
          if (t !== 'media') window.__tsbItemMediaSubFilter = 'all';
          try {
            localStorage.setItem('tsb_item_type_filter', t);
            localStorage.setItem('tsb_item_media_sub', window.__tsbItemMediaSubFilter);
          } catch (_) {}
          syncBox3FilterUI();
          if (t !== 'media') {
            menu.classList.remove('open');
            btn.setAttribute('aria-expanded', 'false');
          }
          applyLiveFilterSortAndRender(true);
        });
      });

      if (subWrap) {
        subWrap.querySelectorAll('.tsb-type-subchip').forEach(ch => {
          ch.addEventListener('click', (e) => {
            e.stopPropagation();
            window.__tsbItemTypeFilter = 'media';
            window.__tsbItemMediaSubFilter = ch.dataset.sub || 'all';
            try {
              localStorage.setItem('tsb_item_type_filter', 'media');
              localStorage.setItem('tsb_item_media_sub', window.__tsbItemMediaSubFilter);
            } catch (_) {}
            syncBox3FilterUI();
            menu.classList.remove('open');
            btn.setAttribute('aria-expanded', 'false');
            applyLiveFilterSortAndRender(true);
          });
        });
      }

      document.addEventListener('click', (e) => {
        if (!menu.contains(e.target) && e.target !== btn) {
          menu.classList.remove('open');
          btn.setAttribute('aria-expanded', 'false');
        }
      });
      document.addEventListener('keydown', (e) => {
        if (e.key === 'Escape') {
          menu.classList.remove('open');
          btn.setAttribute('aria-expanded', 'false');
        }
      });

      syncBox3FilterUI();
    })();
    const srchPanel = shell.querySelector('#tsb-box8-search-panel');
    const srchScope = shell.querySelector('#tsb-box8-search-scope');
    const srchClose = shell.querySelector('#tsb-box8-search-close');
    const srchCount = shell.querySelector('#tsb-box8-search-count');
    const srchList  = shell.querySelector('#tsb-box8-search-results');
    const srchAv    = shell.querySelector('#tsb-srch-scope-av');
    const chatsPane = shell.querySelector('#tsb-box8-chats');
    let __tsbSearchModeActive = false;
    let __tsbSearchSeq = 0;
    let __tsbSearchDebounce = null;

    function syncSearchScopeHeader() {
      const cid = getActiveChatId();
      const meta = (window.__tsbChannelsMeta && window.__tsbChannelsMeta[String(cid)]) || {};
      const title = getActiveChannelTitle() || 'This Channel';
      const firstOpt = srchScope?.querySelector('option[value="current"]');
      if (firstOpt) firstOpt.textContent = meta.broadcast ? 'This Channel' : 'This Chat';
      if (srchAv) {
        if (cid) {
          srchAv.innerHTML = `<img src="/api/channel-browser/chat-photo/${cid}" onerror="this.remove();" alt="">`;
        } else {
          srchAv.textContent = (title[0] || 'C').toUpperCase();
        }
      }
    }

    function renderSearchEmptyPrompt() {
      if (srchCount) srchCount.style.display = 'none';
      if (srchList) {
        srchList.innerHTML = `
          <div class="tsb-srch-empty">
            <svg viewBox="0 0 24 24" width="44" height="44" fill="none" stroke="#64748b" stroke-width="1.6"><circle cx="11" cy="11" r="7"/><path d="M21 21l-4.35-4.35"/></svg>
            <div>Search for messages</div>
          </div>`;
      }
    }

    function enterBox8SearchMode() {
      __tsbSearchModeActive = true;
      syncSearchScopeHeader();
      if (chatsPane) chatsPane.style.display = 'none';
      if (srchPanel) srchPanel.classList.add('active');
    }

    function exitBox8SearchMode() {
      __tsbSearchModeActive = false;
      sInp.value = '';
      sClr.classList.remove('vis');
      committedSearchTags = [];
      tgSearchResults = null;
      if (srchPanel) srchPanel.classList.remove('active');
      if (chatsPane) chatsPane.style.display = '';
      if (srchList) srchList.innerHTML = '';
      if (srchCount) srchCount.style.display = 'none';
      syncBox3And5Header();
    }

    async function executeBox8Search(queryRaw) {
      const q = String(queryRaw || '').trim();
      sClr.classList.toggle('vis', q.length > 0);
      if (!q) {
        if (__tsbSearchModeActive) renderSearchEmptyPrompt();
        return;
      }
      enterBox8SearchMode();
      const mySeq = ++__tsbSearchSeq;
      const caseSensitive = caseBtn.classList.contains('active');
      const scopeVal = (srchScope && srchScope.value) || 'current';
      const activeCid = getActiveChatId();
      const selEl = document.getElementById('channel-select');
      const targetChatIds = (scopeVal === 'all' && selEl)
        ? Array.from(selEl.options).map(o => Number(o.value)).filter(Boolean)
        : (activeCid ? [activeCid] : []);

      if (srchCount) { srchCount.style.display = 'block'; srchCount.textContent = 'Searching...'; }
      const terms = q.split(';').map(t => t.trim()).filter(Boolean);
      const primaryTerm = terms[0] || q;
      let allMatches = [];
      try {
        for (const cid of targetChatIds) {
          const r = await _origFetch(`/api/channel-browser/items?chat_id=${encodeURIComponent(cid)}&q=${encodeURIComponent(primaryTerm)}&limit=71`);
          if (mySeq !== __tsbSearchSeq) return;
          if (r.ok) {
            const arr = await r.json();
            if (Array.isArray(arr)) {
              for (const m of arr) {
                const hay = `${m.text || ''} ${m.file_name || ''}`;
                const ok = terms.every(t => caseSensitive ? hay.includes(t) : hay.toLowerCase().includes(t.toLowerCase()));
                if (ok) allMatches.push(m);
              }
            }
          }
        }
      } catch (_) {}
      if (mySeq !== __tsbSearchSeq) return;
      allMatches.sort((a, b) => (b.date_unix || 0) - (a.date_unix || 0) || (b.message_id - a.message_id));
      if (srchCount) {
        srchCount.style.display = 'block';
        srchCount.textContent = allMatches.length === 1 ? '1 message found' : `${allMatches.length} messages found`;
      }
      if (!srchList) return;
      if (!allMatches.length) {
        srchList.innerHTML = '<div class="tsb-srch-empty"><div>No messages found</div></div>';
        return;
      }
      const escRe = primaryTerm.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
      const hlRe = escRe ? new RegExp(`(${escRe})`, caseSensitive ? 'g' : 'gi') : null;
      srchList.innerHTML = '';
      for (const m of allMatches) {
        const mCid = Number(m.chat_id || activeCid || 0);
        const meta = (window.__tsbChannelsMeta && window.__tsbChannelsMeta[String(mCid)]) || {};
        const cTitle = meta.title || getActiveChannelTitle() || ('Chat ' + mCid);
        const snipRaw = (m.text || m.file_name || ('Message #' + m.message_id)).replace(/\s+/g, ' ').trim();
        const snipHtml = hlRe ? escHtml(snipRaw).replace(hlRe, '<span class="tsb-srch-hl">$1</span>') : escHtml(snipRaw);
        const row = document.createElement('div');
        row.className = 'tsb-srch-row';
        row.dataset.chatId = String(mCid);
        row.dataset.messageId = String(m.message_id);
        const hasThumb = !!(m.has_thumbnail || (Number(m.thumbnail_width || 0) > 0 && Number(m.thumbnail_height || 0) > 0));
        const miniThumbHtml = hasThumb
          ? `<img class="tsb-srch-row-thumb" src="/api/channel-browser/thumbnail/${mCid}/${m.message_id}" loading="lazy" alt="" onerror="this.remove();">`
          : '';
        row.innerHTML = `
          <div class="tsb-srch-row-av" style="background:#3b82f6;">${escHtml((cTitle.match(/\b\w/g)||["C"]).slice(0,2).join("").toUpperCase())}<img src="/api/channel-browser/chat-photo/${mCid}" style="position:absolute;inset:0;" onerror="this.remove();" alt=""></div>
          <div class="tsb-srch-row-body">
            <div class="tsb-srch-row-top">
              <div class="tsb-srch-row-title">${escHtml(cTitle)}</div>
              <div class="tsb-srch-row-date">${escHtml(fmtDialogDate(m.date_unix || 0))}</div>
            </div>
            <div class="tsb-srch-row-snip-wrap">${miniThumbHtml}<div class="tsb-srch-row-snip">${snipHtml}</div></div>
          </div>`;
        row.addEventListener('click', () => {
          srchList.querySelectorAll('.tsb-srch-row.active').forEach(x => x.classList.remove('active'));
          row.classList.add('active');
          forceSwitchChatAndRun(mCid, () => {
            window.__tsbJumpToMessageInstant(mCid, m.message_id);
          });
        });
        srchList.appendChild(row);
      }
    }

    window.__tsbTriggerTelegramSearch = function(queryStr) {
      sInp.value = String(queryStr || '');
      enterBox8SearchMode();
      executeBox8Search(sInp.value);
      sInp.focus();
    };

    const runBox7Search = () => {
      const q = sInp.value || '';
      sClr.classList.toggle('vis', q.length > 0);
      if (q.length > 0) {
        enterBox8SearchMode();
        if (__tsbSearchDebounce) clearTimeout(__tsbSearchDebounce);
        __tsbSearchDebounce = setTimeout(() => executeBox8Search(q), 220);
      } else if (__tsbSearchModeActive) {
        if (__tsbSearchDebounce) clearTimeout(__tsbSearchDebounce);
        renderSearchEmptyPrompt();
      }
    };
    sInp.addEventListener('input', runBox7Search);
    sInp.addEventListener('focus', () => {
      if (__tsbSearchModeActive && !sInp.value.trim()) renderSearchEmptyPrompt();
    });
    sInp.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        if (__tsbSearchDebounce) clearTimeout(__tsbSearchDebounce);
        executeBox8Search(sInp.value);
      } else if (e.key === 'Escape' && __tsbSearchModeActive) {
        e.preventDefault();
        exitBox8SearchMode();
      }
    });
    sClr.addEventListener('click', () => {
      sInp.value = '';
      sClr.classList.remove('vis');
      if (__tsbSearchModeActive) renderSearchEmptyPrompt();
      sInp.focus();
    });
    srchClose?.addEventListener('click', exitBox8SearchMode);
    srchScope?.addEventListener('change', () => {
      if (sInp.value.trim()) executeBox8Search(sInp.value);
    });
    scopeSel.addEventListener('change', () => {
      if (srchScope && (scopeSel.value === 'current' || scopeSel.value === 'all')) {
        srchScope.value = scopeSel.value;
      }
      if (sInp.value.trim()) executeBox8Search(sInp.value);
    });

    // Observe #channel-select options & #channel-status so Box 8 / Box 3 / Box 5 stay 100% live-synced
    const sel = document.getElementById('channel-select');
    if (sel) {
      let __lastPinChat = '';
      const maybeRefreshPin = () => {
        if (sel.value && sel.value !== __lastPinChat) {
          __lastPinChat = sel.value;
          refreshPinnedMessageBar(sel.value);
        }
      };
      new MutationObserver(() => { syncBox8ChatsList(); syncBox3And5Header(); maybeRefreshPin(); }).observe(sel, { childList: true, subtree: true });
      sel.addEventListener('change', () => {
        if (__tsbLastActiveChatId && __tsbLastActiveChatId !== String(sel.value || '')) {
          saveCurrentChatScrollState(__tsbLastActiveChatId);
        }
        __tsbChatSwitchGen++;
        __tsbLastActiveChatId = String(sel.value || '');
        __tsbInHistoryWindow = false;
        __tsbLoadingOlder = false;
        __tsbJumpLockUntil = 0;
        syncBox8ChatsList();
        syncBox3And5Header();
        maybeRefreshPin();
      });
    }
    const legacyStatus = document.getElementById('channel-status');
    if (legacyStatus) {
      new MutationObserver(syncBox3And5Header).observe(legacyStatus, { childList: true, characterData: true, subtree: true });
    }

    shell.querySelector('#tsb-hdr-disc-btn')?.addEventListener('click', () => {
      const selEl = document.getElementById('channel-select');
      const meta = selEl && window.__tsbChannelsMeta[String(selEl.value)];
      if (meta && meta.linked_chat_id && selEl) {
        const lid = String(meta.linked_chat_id);
        if (Array.from(selEl.options).some(o => o.value === lid)) {
          selEl.value = lid;
          selEl.dispatchEvent(new Event('change', { bubbles: true }));
          syncBox8ChatsList();
          syncBox3And5Header();
          refreshPinnedMessageBar(lid);
        }
      }
    });
    // v4.37.0 Telegram Desktop TopBarWidget Selection Actions + Delete/Backspace/Escape keybinds
    // (1:1 port of history_view_top_bar_widget.cpp & history_view_list_widget.cpp:4337)
    const resolveSelectedItems = () => selState.orderedIds
      .map(id => tgItemCache.get(Number(id)) || (tgMasterItems || []).find(x => Number(x.message_id) === Number(id)))
      .filter(Boolean);
    shell.querySelector('#tsb-sel-fwd-btn')?.addEventListener('click', (e) => {
      e.preventDefault();
      e.stopPropagation();
      const items = resolveSelectedItems();
      if (items.length) openForwardShareBox(items);
    });
    shell.querySelector('#tsb-sel-del-btn')?.addEventListener('click', (e) => {
      e.preventDefault();
      e.stopPropagation();
      const items = resolveSelectedItems();
      if (items.length) openDeleteMessagesBox(items, () => clearAllSelection());
    });
    shell.querySelector('#tsb-sel-cancel-btn')?.addEventListener('click', (e) => {
      e.preventDefault();
      e.stopPropagation();
      clearAllSelection();
    });
    if (!window.__tsbDelKeyBound) {
      window.__tsbDelKeyBound = true;
      document.addEventListener('keydown', (e) => {
        const ae = document.activeElement;
        if (ae && (['INPUT', 'TEXTAREA', 'SELECT'].includes(ae.tagName) || ae.isContentEditable)) return;
        const dlgOpen = !!document.querySelector('#tsb-tg-dialog-bg.open, #tsb-uq-modal.open, #tsb-sfb-modal.open');
        if (dlgOpen) return;
        if (!selState.orderedIds.length) return;
        if (e.key === 'Delete' || e.key === 'Backspace') {
          e.preventDefault();
          const items = selState.orderedIds.map(id => tgItemCache.get(id)).filter(Boolean);
          if (items.length) openDeleteMessagesBox(items, () => clearAllSelection());
        } else if (e.key === 'Escape') {
          e.preventDefault();
          clearAllSelection();
        }
      });
    }

    shell.querySelector('#tsb-hdr-more-btn')?.addEventListener('click', () => {
      document.getElementById('channel-refresh-btn')?.click();
      refreshChannelsMetadata();
    });

    window.__tsbJumpToMessageInstant = async function(targetChatId, targetMid, jumpOpts) {
      const mid = Number(targetMid || 0);
      const chatId = Number(targetChatId || getActiveChatId() || 0);
      if (!mid || !chatId) return;
      const myGen = __tsbChatSwitchGen;
      __tsbAtBottomPinned = false;
      __tsbJumpLockUntil = Date.now() + 1200;
      const scrollExactToRow = () => {
        if (myGen !== __tsbChatSwitchGen || Number(getActiveChatId()) !== chatId) return false;
        const feedEl = document.getElementById('channel-items');
        const row = feedEl ? feedEl.querySelector(`.tg-msg-row[data-message-id="${mid}"]`) : null;
        if (!feedEl || !row) return false;
        feedEl.dataset.tsbUserScrolledUp = '1';
        const hasExplicitOff = jumpOpts && typeof jumpOpts.offsetPx === 'number';
        const targetTop = hasExplicitOff
          ? Math.max(0, row.offsetTop + jumpOpts.offsetPx)
          : Math.max(0, row.offsetTop - Math.floor((feedEl.clientHeight - row.offsetHeight) / 2));
        feedEl.scrollTop = targetTop;
        requestAnimationFrame(() => {
          if (myGen !== __tsbChatSwitchGen) return;
          const r2 = feedEl.querySelector(`.tg-msg-row[data-message-id="${mid}"]`);
          if (r2) {
            feedEl.scrollTop = hasExplicitOff
              ? Math.max(0, r2.offsetTop + jumpOpts.offsetPx)
              : Math.max(0, r2.offsetTop - Math.floor((feedEl.clientHeight - r2.offsetHeight) / 2));
          }
          saveCurrentChatScrollState(chatId);
        });
        if (!jumpOpts || !jumpOpts.silentFlash) {
          row.classList.remove('tsb-jump-flash');
          void row.offsetWidth;
          row.classList.add('tsb-jump-flash');
          setTimeout(() => row.classList.remove('tsb-jump-flash'), 2000);
        }
        document.getElementById('tsb-scroll-bottom-btn')?.classList.add('visible');
        return true;
      };
      if (Number(getActiveChatId()) === chatId && scrollExactToRow()) return;
      try {
        const r = await _origFetch(`/api/channel-browser/around?chat_id=${encodeURIComponent(chatId)}&message_id=${encodeURIComponent(mid)}&limit=45`);
        if (myGen !== __tsbChatSwitchGen || Number(getActiveChatId()) !== chatId) return;
        if (r.ok) {
          const arr = await r.json();
          if (myGen !== __tsbChatSwitchGen || Number(getActiveChatId()) !== chatId) return;
          if (Array.isArray(arr) && arr.length) {
            tgMasterItems = arr.slice();
            tgSearchResults = null;
            __tsbInHistoryWindow = true;
            __tsbHasMoreOlder = true;
            arr.forEach(x => tgItemCache.set(Number(x.message_id), x));
            hydrateSpecialMessagesFromCache(arr);
            const base = tgMasterItems.slice();
            tgVisibleItems = base.sort((a, b) => (a.date_unix || a.date || 0) - (b.date_unix || b.date || 0) || (a.message_id - b.message_id));
            renderFeedView(true, { skipAutoScroll: true });
            if (!scrollExactToRow()) showTgToast(`Loaded history around #${mid}`);
            const __cKey = String(chatId);
            if (typeof window.__tsbFetchChatTotalCount === 'function') window.__tsbFetchChatTotalCount(__cKey);
            return;
          }
        }
      } catch (_) {}
      if (myGen === __tsbChatSwitchGen) {
        if (jumpOpts && jumpOpts.silentFlash) {
          // Silent fallback to Mechanism A (latest message at bottom) if saved history anchor is unavailable
          __tsbAtBottomPinned = true;
          __tsbInHistoryWindow = false;
          __tsbJumpLockUntil = 0;
          const feedEl = document.getElementById('channel-items');
          if (feedEl) {
            feedEl.dataset.tsbUserScrolledUp = '';
            feedEl.scrollTop = feedEl.scrollHeight;
          }
          __tsbChatScrollMem[String(chatId)] = { atBottom: true, anchorMsgId: 0, anchorOffsetPx: 0, inHistoryWindow: false };
          persistChatScrollMem();
        } else {
          showTgToast(`Message #${mid} could not be loaded`);
        }
      }
    };

    window.__tsbChatTotalCount = window.__tsbChatTotalCount || {};
    window.__tsbFetchChatTotalCount = async function(chatId) {
      if (!chatId) return;
      const key = String(chatId);
      const now = Date.now();
      window.__tsbChatTotalFetchTs = window.__tsbChatTotalFetchTs || {};
      if (window.__tsbChatTotalFetchTs[key] && (now - window.__tsbChatTotalFetchTs[key]) < 15000) return;
      window.__tsbChatTotalFetchTs[key] = now;
      try {
        const r = await _origFetch(`/api/channel-browser/chat-stats?chat_id=${encodeURIComponent(key)}`);
        if (r.ok) {
          const d = await r.json();
          if (d && Number(d.total_count) > 0) {
            window.__tsbChatTotalCount[key] = Number(d.total_count);
            if (typeof applyLiveFilterSortAndRender === 'function') applyLiveFilterSortAndRender(false);
          }
        }
      } catch (_) {}
    };

    let __tsbLoadingNewer = false;
    window.__tsbLoadNewerAtBottom = async function() {
      if (__tsbLoadingNewer || !__tsbInHistoryWindow || committedSearchTags.length > 0) return;
      const chatId = getActiveChatId();
      if (!chatId || !tgMasterItems.length) return;
      let newestId = 0;
      for (const x of tgMasterItems) {
        const m = Number(x.message_id || 0);
        if (m > newestId) newestId = m;
      }
      if (newestId <= 0) return;
      __tsbLoadingNewer = true;
      try {
        const r = await _origFetch(`/api/channel-browser/items?chat_id=${encodeURIComponent(chatId)}&limit=40&offset_id=${encodeURIComponent(newestId)}&direction=newer`);
        if (r.ok) {
          const arr = await r.json();
          if (Array.isArray(arr) && arr.length > 0) {
            const seen = new Set(tgMasterItems.map(x => Number(x.message_id)));
            let added = 0;
            for (const x of arr) {
              const id = Number(x.message_id);
              if (!seen.has(id)) {
                seen.add(id);
                tgMasterItems.push(x);
                tgItemCache.set(id, x);
                added++;
              }
            }
            if (added > 0) {
              const base = (tgSearchResults !== null) ? tgSearchResults : tgMasterItems;
              tgVisibleItems = base.slice().sort((a, b) => (a.date_unix || a.date || 0) - (b.date_unix || b.date || 0) || (a.message_id - b.message_id));
              renderFeedView(true, { preserveScrollAnchor: true });
            } else {
              __tsbInHistoryWindow = false;
            }
          } else {
            __tsbInHistoryWindow = false;
          }
        }
      } catch (_) {}
      __tsbLoadingNewer = false;
    };

    window.__tsbLoadOlderAtTop = async function() {
      if (__tsbLoadingOlder || !__tsbHasMoreOlder || committedSearchTags.length > 0) return;
      if (__tsbAtBottomPinned || Date.now() < __tsbChatOpenUntil) return;
      const chatId = getActiveChatId();
      if (!chatId || !tgMasterItems.length) return;
      let oldestId = Infinity;
      for (const x of tgMasterItems) {
        const m = Number(x.message_id || 0);
        if (m > 0 && m < oldestId) oldestId = m;
      }
      if (!isFinite(oldestId) || oldestId <= 1) { __tsbHasMoreOlder = false; return; }
      __tsbLoadingOlder = true;
      try {
        const r = await _origFetch(`/api/channel-browser/items?chat_id=${encodeURIComponent(chatId)}&limit=40&offset_id=${encodeURIComponent(oldestId)}&tsb_top_page=1`);
        if (r.ok) {
          const arr = await r.json();
          if (Array.isArray(arr) && arr.length > 0) {
            const seen = new Set(tgMasterItems.map(x => Number(x.message_id)));
            let added = 0;
            for (const x of arr) {
              const id = Number(x.message_id);
              if (!seen.has(id)) {
                seen.add(id);
                tgMasterItems.push(x);
                tgItemCache.set(id, x);
                added++;
              }
            }
            if (added > 0) {
              // Re-sort visible list and prepend while preserving exact scroll anchor!
              const base = (tgSearchResults !== null) ? tgSearchResults : tgMasterItems;
              tgVisibleItems = base.slice().sort((a, b) => (a.date_unix || a.date || 0) - (b.date_unix || b.date || 0) || (a.message_id - b.message_id));
              renderFeedView(true, { preserveScrollAnchor: true });
            } else {
              __tsbHasMoreOlder = false;
            }
          } else {
            __tsbHasMoreOlder = false;
          }
        }
      } catch (_) {}
      finally {
        setTimeout(() => { __tsbLoadingOlder = false; }, 250);
      }
    };

    const pinBar = shell.querySelector('#tsb-pinned-bar');
    pinBar?.addEventListener('click', (ev) => {
      if (ev.target.closest('#tsb-pin-close')) return;
      const mid = pinBar.dataset.pinMsgId;
      if (!mid) return;
      window.__tsbJumpToMessageInstant(getActiveChatId(), mid);
    });
    shell.querySelector('#tsb-pin-close')?.addEventListener('click', (ev) => {
      ev.stopPropagation();
      pinBar?.classList.remove('visible');
    });

    const sbBtn = shell.querySelector('#tsb-scroll-bottom-btn');
    // User-gesture-only unpinning (1:1 with Telegram Desktop HistoryWidget!)
    feed.addEventListener('wheel', (e) => {
      if (e.deltaY < 0) __tsbAtBottomPinned = false;
    }, { passive: true });
    feed.addEventListener('pointerdown', () => {
      if (feed.scrollHeight > feed.clientHeight + 40) __tsbAtBottomPinned = false;
    }, { passive: true });
    document.addEventListener('keydown', (e) => {
      if (['ArrowUp', 'PageUp', 'Home'].includes(e.key) && document.activeElement && !['INPUT', 'TEXTAREA'].includes(document.activeElement.tagName) && !document.activeElement.isContentEditable) {
        __tsbAtBottomPinned = false;
      }
    });
    feed.addEventListener('load', () => {
      if (!window.__tsbIsMarqueeDragging && viewPrefs.sortBy === 'date-asc' && __tsbAtBottomPinned && Date.now() > __tsbJumpLockUntil) {
        feed.scrollTop = feed.scrollHeight;
      }
    }, true);
    if (typeof ResizeObserver === 'function') {
      new ResizeObserver(() => {
        if (!window.__tsbIsMarqueeDragging && viewPrefs.sortBy === 'date-asc' && __tsbAtBottomPinned && Date.now() > __tsbJumpLockUntil) {
          feed.scrollTop = feed.scrollHeight;
        }
      }).observe(feed);
    }
    feed.addEventListener('scroll', () => {
      if (window.__tsbIsMarqueeDragging) return;
      const dist = feed.scrollHeight - feed.scrollTop - feed.clientHeight;
      if (dist <= 24 && !__tsbInHistoryWindow && Date.now() > __tsbJumpLockUntil) {
        __tsbAtBottomPinned = true;
      }
      const up = (!__tsbAtBottomPinned && dist > 180) || __tsbInHistoryWindow;
      feed.dataset.tsbUserScrolledUp = up ? '1' : '';
      if (sbBtn) sbBtn.classList.toggle('visible', up);
      if (Date.now() >= __tsbChatOpenUntil) {
        clearTimeout(feed.__tsbScrollSaveTimer);
        feed.__tsbScrollSaveTimer = setTimeout(() => saveCurrentChatScrollState(getActiveChatId()), 120);
      }
      if (!__tsbAtBottomPinned && Date.now() >= __tsbChatOpenUntil && feed.scrollTop < 100 && feed.scrollHeight > feed.clientHeight + 160 && dist > 120) {
        window.__tsbLoadOlderAtTop();
      }
      if (__tsbInHistoryWindow && Date.now() >= __tsbChatOpenUntil && dist < 120 && feed.scrollHeight > feed.clientHeight + 80) {
        window.__tsbLoadNewerAtBottom();
      }
    });
    sbBtn?.addEventListener('click', async () => {
      __tsbAtBottomPinned = true;
      __tsbJumpLockUntil = 0;
      feed.dataset.tsbUserScrolledUp = '';
      const curId = String(getActiveChatId() || '');
      if (curId) {
        __tsbChatScrollMem[curId] = { atBottom: true, anchorMsgId: 0, anchorOffsetPx: 0, inHistoryWindow: false };
        persistChatScrollMem();
      }
      if (__tsbInHistoryWindow) {
        __tsbInHistoryWindow = false;
        const cid = getActiveChatId();
        if (cid) {
          try {
            const r = await _origFetch(`/api/channel-browser/items?chat_id=${encodeURIComponent(cid)}&limit=71`);
            if (r.ok) {
              const arr = await r.json();
              if (Array.isArray(arr)) {
                tgMasterItems = arr;
                arr.forEach(x => tgItemCache.set(Number(x.message_id), x));
                __tsbRenderedChatId = '';
                applyLiveFilterSortAndRender(true);
              }
            }
          } catch (_) {}
        }
      }
      feed.scrollTo({ top: feed.scrollHeight, behavior: 'smooth' });
    });

    if (composer && !composer.querySelector('#tsb-silent-toggle')) {
      const sendBtn = composer.querySelector('#channel-compose-submit, button[type="submit"], #channel-send-btn, .send-btn');
      const bellBtn = document.createElement('button');
      bellBtn.type = 'button';
      bellBtn.id = 'tsb-silent-toggle';
      bellBtn.className = 'tsb-comp-ico-btn';
      bellBtn.title = 'Toggle Silent Broadcast';
      bellBtn.textContent = '🔔';
      bellBtn.addEventListener('click', () => {
        const on = bellBtn.classList.toggle('silent-on');
        bellBtn.textContent = on ? '🔕' : '🔔';
        window.__tsbSilentBroadcast = on;
      });
      const emoBtn = document.createElement('button');
      emoBtn.type = 'button';
      emoBtn.id = 'tsb-comp-emoji-btn';
      emoBtn.className = 'tsb-comp-ico-btn';
      emoBtn.title = 'Insert emoji';
      emoBtn.textContent = '☺';
      emoBtn.addEventListener('click', () => {
        const ed = composer.querySelector('[contenteditable="true"], textarea, input[type="text"]');
        if (ed) {
          if (ed.isContentEditable) ed.textContent += '🔥';
          else ed.value += '🔥';
          ed.focus();
        }
      });
      if (sendBtn && sendBtn.parentElement) {
        sendBtn.parentElement.insertBefore(bellBtn, sendBtn);
        sendBtn.parentElement.insertBefore(emoBtn, sendBtn);
      } else {
        composer.appendChild(bellBtn);
        composer.appendChild(emoBtn);
      }
    }

    syncBox8ChatsList();
    syncBox3And5Header();
    renderSpecialMessagesList();
    refreshChannelsMetadata();
    if (sel && sel.value) refreshPinnedMessageBar(sel.value);
  }

  // v4.30.0: Mount Telegram layout cleanly on boot & obey configurable Startup Landing Page (default = Dashboard, ZERO flash)
  let __tsbInitialAutoRouted = false;
  function resolveInitialStartupPage() {
    const hash = (window.location.hash || '').replace('#', '').trim().toLowerCase();
    if (hash === 'dashboard' || hash === 'channel' || hash === 'settings') return hash;
    let pref = 'dashboard';
    try { pref = (localStorage.getItem('tsb_startup_page') || 'dashboard').trim().toLowerCase(); } catch (_) {}
    if (pref === 'last') {
      try {
        const last = (localStorage.getItem('tsb_last_visited_page') || 'dashboard').trim().toLowerCase();
        return (last === 'channel' || last === 'settings') ? last : 'dashboard';
      } catch (_) { return 'dashboard'; }
    }
    return (pref === 'channel' || pref === 'settings') ? pref : 'dashboard';
  }
  function bootTelegramV421() {
    ensureTelegramDrawer();
    mountTelegramV421Layout();
    if (!__tsbInitialAutoRouted) {
      __tsbInitialAutoRouted = true;
      const target = resolveInitialStartupPage();
      if (target === 'channel') {
        navigateViaTelegramDrawer('channels');
      } else if (target === 'settings') {
        navigateViaTelegramDrawer('settings');
      } else {
        // Stay on Dashboard with zero flash; ensure topbar & drawer stay synced
        syncSubpageTopbar();
      }
      // Sync localStorage startup preference with backend telestreambot.settings.json silently
      fetch('/api/config/userbot-settings').then(r => r.ok ? r.json() : null).then(d => {
        const sp = d && d.settings && d.settings.startup_page;
        if (sp && ['dashboard', 'channel', 'settings', 'last'].includes(sp)) {
          try {
            const prev = localStorage.getItem('tsb_startup_page');
            localStorage.setItem('tsb_startup_page', sp);
            if (!prev && !window.location.hash && sp !== 'dashboard') {
              const nextTarget = resolveInitialStartupPage();
              if (nextTarget === 'channel') navigateViaTelegramDrawer('channels');
              else if (nextTarget === 'settings') navigateViaTelegramDrawer('settings');
            }
          } catch (_) {}
        }
      }).catch(() => {});
    } else {
      syncSubpageTopbar();
    }
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', bootTelegramV421);
  else bootTelegramV421();
  function upgradeMultiUploadSelect() {
    const sel = document.getElementById('channel-multi-upload-mode');
    if (!sel || sel.dataset.tsbV432Upgraded === '1') return;
    sel.dataset.tsbV432Upgraded = '1';
    const prevVal = sel.value || 'queue';
    const opts = [
      ['queue', 'Sequential Queue (1 file at a time — safest)'],
      ['parallel2', 'Parallel mode (2 simultaneous uploads — strict FIFO)'],
      ['parallel3', 'Parallel mode (3 simultaneous uploads — strict FIFO)'],
      ['parallel4', 'Parallel mode (4 simultaneous uploads — balanced FIFO)'],
      ['parallel5', 'Parallel mode (5 simultaneous uploads — high bandwidth)'],
      ['parallel6', 'Parallel mode (6 simultaneous uploads — high bandwidth)'],
      ['parallel7', 'Parallel mode (7 simultaneous uploads — aggressive)'],
      ['parallel8', 'Parallel mode (8 simultaneous uploads — Telegram Desktop max)']
    ];
    sel.innerHTML = opts.map(([v, t]) => `<option value="${v}">${t}</option>`).join('');
    if (opts.some(([v]) => v === prevVal)) sel.value = prevVal;
    sel.addEventListener('change', () => {
      const m = String(sel.value || 'queue');
      const n = m === 'queue' ? 1 : (parseInt(m.replace('parallel', ''), 10) || 4);
      const concEl = document.getElementById('tsb-s-max-conc');
      if (concEl) concEl.value = String(n);
      window.__tsbMaxConcurrentUploads = n;
    });
  }

  setInterval(() => {
    ensureTelegramDrawer();
    upgradeMultiUploadSelect();
    const chPage = document.getElementById('page-channel') || document.getElementById('view-channel-browser');
    if (chPage && !document.getElementById('tsb-tg-shell')) {
      mountTelegramV421Layout();
    }
    syncSubpageTopbar();
    if (document.getElementById('tsb-tg-shell')) {
      syncBox3And5Header();
    }
  }, 600);

})();
)TSBTG";
inline constexpr std::string_view kTgFeedAndQueueJs{kTgFeedAndQueueJsBuf, sizeof(kTgFeedAndQueueJsBuf) - 1};

} // namespace tsb::assets
