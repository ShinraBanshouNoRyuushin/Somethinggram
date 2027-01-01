/*
TeleStream Engine — Native Telegram Desktop Settings Section & Modal Layer.
Uses 100% official Telegram Desktop native GUI management protocol
(Settings::Section, Ui::VerticalLayout, Ui::GenericBox, SingleChoiceBox, st::* themes).
Zero HTML/JS/CSS/WebView and zero floating QWidget windows.
*/
#pragma once

#include "settings/settings_type.h"
#include <memory>

class QObject;

namespace Ui {
class BoxContent;
class RpWidget;
class Show;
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

[[nodiscard]] bool IsSomethinggramSplitNicActive();

void AddSomethinggramRoutedNicSection(
	not_null<Ui::VerticalLayout*> container,
	std::shared_ptr<Ui::Show> show,
	Fn<void()> onRoutingChanged = nullptr);

void SetupSomethinggramResizableProxiesBox(
	not_null<Ui::BoxContent*> box,
	not_null<Ui::VerticalLayout*> inner,
	Ui::RpWidget *about,
	int rowHeight,
	Fn<void(int, int)> setDimensionsCb);

} // namespace Settings
