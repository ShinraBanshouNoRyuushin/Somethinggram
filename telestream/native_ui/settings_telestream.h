/*
TeleStream Engine — Native Telegram Desktop Settings Section & Modal Layer.
Uses 100% official Telegram Desktop native GUI management protocol
(Settings::Section, Ui::VerticalLayout, Ui::GenericBox, SingleChoiceBox, st::* themes).
Zero HTML/JS/CSS/WebView and zero floating QWidget windows.
*/
#pragma once

#include "settings/settings_type.h"

class QObject;

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Window {
class Controller;
} // namespace Window

namespace Settings {

[[nodiscard]] Type TeleStreamId();

void FillTeleStreamContent(
	not_null<Ui::VerticalLayout*> container,
	not_null<Window::Controller*> window);

void ShowTeleStreamBox(not_null<Window::Controller*> window);

void AttachTeleStreamShortcuts(not_null<QObject*> app);

} // namespace Settings
