// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QFrame>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QWidget;

// Asks for a device's password before it connects, when none is saved. False: the person
// cancelled. remember: they want it kept in the system's password store.
bool askForPassword(QWidget *parent, const kvmux::DeviceConfig &device, QString *password, bool *remember);

// Over the picture of a session that failed: what went wrong, and a way to try again. After a
// refused login it also takes another password.
class FailurePanel : public QFrame {
	Q_OBJECT
public:
	explicit FailurePanel(QWidget *parent);

	// loginRefused: ask for a password too. user: whose, for the label.
	// passwordMissing: none was given at all, so this is a question, not a refusal.
	void showFailure(const QString &message, bool loginRefused, const QString &user, bool passwordMissing = false);
	void place(); // in the middle of its parent

signals:
	void retryRequested();
	// remember: keep it in the system's password store.
	void passwordEntered(const QString &password, bool remember);

private:
	QLabel *m_title = nullptr, *m_message = nullptr;
	QLineEdit *m_password = nullptr;
	QCheckBox *m_remember = nullptr;
	QPushButton *m_retry = nullptr;
	bool m_login = false;
};
