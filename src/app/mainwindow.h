#pragma once

#include "core/devicestore.h"
#include "core/secretstore.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>

class QAction;
class QListWidget;
class QListWidgetItem;
class SessionWindow;

// The device list: add, edit, remove, and open a window on each. Several can be open at once.
class MainWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit MainWindow(QWidget *parent = nullptr);

private:
	void refresh();
	QString selectedId() const;
	void addDevice();
	void editDevice();
	void removeDevice();
	void connectDevice();
	void openSession(kvmux::DeviceConfig config);
	void updateActions();

	kvmux::DeviceStore m_store;
	kvmux::SecretStore m_secrets;
	QListWidget *m_list = nullptr;
	QAction *m_connect = nullptr, *m_edit = nullptr, *m_remove = nullptr;
	QHash<QString, QPointer<SessionWindow>> m_sessions;
};
