#pragma once

#include <QtCore/QObject>

class QApplication;
class QWidget;
class QTabWidget;
class QLabel;
class QTableWidget;
class QComboBox;
class QCheckBox;
class QSpinBox;
class QPlainTextEdit;
class QPushButton;
class QTimer;

namespace TeleStream {

// Pure native Qt6 TeleStream Control Room window (zero WebView2, zero Q_OBJECT/AUTOMOC needed).
class ControlRoomController : public QObject {
public:
    explicit ControlRoomController(QApplication* app);
    ~ControlRoomController() override;

    void showAndRaise();
    void toggle();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    void refreshAll();
    void refreshDashboard();
    void refreshUploadQueue();
    void refreshInterfaces();
    void refreshLogs();

    QApplication* app_ = nullptr;
    QWidget* window_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTimer* refresh_timer_ = nullptr;

    // Dashboard widgets
    QLabel* lbl_status_ = nullptr;
    QLabel* lbl_security_ = nullptr;
    QLabel* lbl_uptime_ = nullptr;

    // Upload Queue widgets
    QTableWidget* tbl_uploads_ = nullptr;
    QSpinBox* spin_slots_ = nullptr;

    // Streaming Server widgets
    QCheckBox* chk_server_ = nullptr;
    QSpinBox* spin_port_ = nullptr;
    QSpinBox* spin_cache_sec_ = nullptr;
    QLabel* lbl_server_url_ = nullptr;
    QLabel* lbl_token_ = nullptr;

    // Network & MTU widgets
    QTableWidget* tbl_nics_ = nullptr;
    QComboBox* cmb_upload_nic_ = nullptr;
    QComboBox* cmb_download_nic_ = nullptr;
    QCheckBox* chk_mtu_auto_ = nullptr;
    QSpinBox* spin_mtu_target_ = nullptr;
    QLabel* lbl_proxy_status_ = nullptr;

    // Console widgets
    QPlainTextEdit* txt_logs_ = nullptr;
    QLabel* lbl_log_paths_ = nullptr;
};

} // namespace TeleStream
