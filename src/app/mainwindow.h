// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/devicestore.h"
#include "core/mcp/mcphttp.h"
#include "core/mcp/mcpserver.h"
#include "core/secretstore.h"
#include "core/sessionmanager.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QMainWindow>
#include <QPointer>

class QAction;
class QComboBox;
class QLineEdit;
class NoticeBar;
class QLabel;
class DeviceList;
class QListWidgetItem;
class QStackedWidget;
class QPushButton;
class QToolButton;
class QSystemTrayIcon;
class SessionWindowBase;

// The device list: add, edit, remove, and open a window on each. Several can be open at once.
// It also holds what agents connect to: the sessions, and the MCP server when it is switched on.
class MainWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit MainWindow(QWidget *parent = nullptr);

private:
	void refresh();
	void updateThumbnails();
	QString selectedId() const;
	void addDevice();
	void editDevice();
	// The page that adds or edits a device, in the place of the list.
	void openDevicePage(const kvmux::DeviceConfig &config);
	void closePages();
	void saveOrder();
	bool eventFilter(QObject *watched, QEvent *event) override;
	void closeEvent(QCloseEvent *event) override;
	bool event(QEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void saveGeometryNow();
	void removeDevice();
	void removeConfirmed(const QString &id);
	void connectDevice();
	// Into the system's password store, saying so while that takes long and when it fails.
	void storePassword(const QString &deviceId, const QString &deviceName, const QString &password);
	void showSession(kvmux::Session *session);
	void updateActions();
	void buildAgentsMenu();
	void buildAppearanceButton();
	// The page that lets the person pick one of a device's machines, then opens it.
	void openPortPage(const kvmux::DeviceConfig &config, const QString &password);
	void buildToolsMenu();
	void buildHelpMenu();
	void openAboutPage();
	// Remembers when a device was last connected to, for the order "recently connected".
	void noteConnected(const QString &deviceId);
	void showViewButton();
	void showGroupButton();
	void showDeviceMenu(const QPoint &position);
	// The menu of a heading in the grouped list, and what a click on it does.
	void showHeaderMenu(const QPoint &position);
	void setCollapsed(const QString &driver, bool collapsed);
	// The hosts of ~/.ssh/config, as devices that are found, not saved.
	void findSshHosts();
	// A page that makes a saved device of a found one.
	void saveFoundDevice();
	void applyAgentSettings();
	void buildTray();
	void updateTray();

	kvmux::DeviceStore m_store;
	kvmux::SecretStore m_secrets;
	DeviceList *m_list = nullptr;
	QPushButton *m_connect = nullptr;
	QLineEdit *m_search = nullptr; // shows only the devices that match
	QComboBox *m_sort = nullptr;   // the order of the list
	QToolButton *m_view = nullptr; // rows or tiles
	QToolButton *m_group = nullptr; // a heading for each kind of device
	QAction *m_showSshHosts = nullptr; // null in a build without SSH
	QFileSystemWatcher m_sshWatcher; // the folder of ~/.ssh/config
	QHash<QString, QString> m_foundDetails; // what a found device's row says under its name
	QStackedWidget *m_pages = nullptr; // the list, and over it what edits a device
	QLabel *m_subtitle = nullptr;
	NoticeBar *m_notice = nullptr;
	void keepSizeAcrossScale();
	qreal m_scale = 0;   // the screen's scale the size below was seen at
	QSize m_sizeAtScale; // the window's size, in the units that do not change with the scale
	kvmux::SessionManager m_manager{&m_store, &m_secrets};
	kvmux::McpServer m_mcp{&m_manager};
	kvmux::McpHttpServer m_http{&m_mcp};
	QAction *m_allowAgents = nullptr, *m_showAgents = nullptr, *m_copyAgentSetup = nullptr;
	QLabel *m_agentStatus = nullptr;
	QToolButton *m_appearance = nullptr; // dark, light or as the system: a click goes to the next
	QSystemTrayIcon *m_tray = nullptr; // null where the system has no tray
	QHash<QString, QPointer<SessionWindowBase>> m_windows;
};
