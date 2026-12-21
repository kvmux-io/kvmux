// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "editpage.h"

#include "core/types.h"

#include <QHash>

#include <functional>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

// Adds or edits one saved device. The fields follow the chosen type: each driver names the
// settings of its own (DriverRegistry::Field). The device's actions are listed below them; one
// is edited on a page of its own (ActionPage), which the owner shows when asked.
class DevicePage : public EditPage {
	Q_OBJECT
public:
	// config with an empty id: a new device.
	explicit DevicePage(const kvmux::DeviceConfig &config, QWidget *parent = nullptr);

	// What the fields say now, checked or not: for the action page, which shows and tries an
	// action against it.
	kvmux::DeviceConfig draft() const;
	// From the action page: puts the action at row, or adds it when row is -1.
	void setAction(int row, const kvmux::DeviceAction &action);

signals:
	// password: the one typed. Empty when editing means "keep the one stored".
	void saved(const kvmux::DeviceConfig &config, const QString &password);
	// The person wants to add (row -1) or change an action.
	void actionEditRequested(int row);

protected:
	bool isChanged() const override;
	bool save() override;

private:
	void driverChanged();
	void showActions();
	static QString fieldValue(const QWidget *field);

	kvmux::DeviceConfig m_config; // as it was given, with the actions as they are now
	QFormLayout *m_form = nullptr;
	QLineEdit *m_name = nullptr;
	QComboBox *m_driver = nullptr;
	QLineEdit *m_url = nullptr;
	QLineEdit *m_user = nullptr;
	QLabel *m_userHint = nullptr;
	QLineEdit *m_password = nullptr;
	QHash<QString, QWidget *> m_fields; // the driver's own settings, by key
	QString m_defaultUser;                // of the type chosen before, to tell an untouched field
	QListWidget *m_actions = nullptr;
	QPushButton *m_editAction = nullptr, *m_removeAction = nullptr, *m_runAction = nullptr;
	QLabel *m_actionStatus = nullptr;
	QString m_startState; // the fields when the page opened, to tell a change
	QString state() const;
};

// One action's settings. The rows follow the kind.
class ActionPage : public EditPage {
	Q_OBJECT
public:
	ActionPage(const kvmux::DeviceAction &action, bool isNew, const QString &backText, QWidget *parent = nullptr);

signals:
	void done(const kvmux::DeviceAction &action);

protected:
	bool isChanged() const override;
	bool save() override;

private:
	void kindChanged();
	kvmux::DeviceAction collect() const;

	kvmux::DeviceAction m_action;
	QString m_startState;
	QFormLayout *m_form = nullptr;
	QLineEdit *m_name = nullptr, *m_target = nullptr;
	QComboBox *m_kind = nullptr, *m_method = nullptr;
	QPlainTextEdit *m_headers = nullptr, *m_body = nullptr;
	QLabel *m_note = nullptr;
	QCheckBox *m_confirm = nullptr, *m_agents = nullptr;
};

// Runs one action for a person at window: asks first when the action wants that, and tells
// the outcome through say (a status line); a failure also gets a message box.
void runDeviceAction(QWidget *window, const kvmux::DeviceConfig &device, const kvmux::DeviceAction &action,
	std::function<void(const QString &message)> say);
