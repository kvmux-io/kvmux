// SPDX-License-Identifier: Apache-2.0
#include "passwordprompt.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

using namespace kvmux;

bool askForPassword(QWidget *parent, const DeviceConfig &device, QString *password, bool *remember)
{
	QDialog dialog(parent);
	dialog.setObjectName(QStringLiteral("passwordPrompt"));
	dialog.setWindowTitle(QObject::tr("Password for %1").arg(device.name));
	auto *layout = new QVBoxLayout(&dialog);
	layout->setContentsMargins(20, 18, 20, 16);
	layout->setSpacing(10);
	auto *text = new QLabel(device.user.isEmpty()
		? QObject::tr("No password is saved for %1. Enter it to connect.").arg(device.name)
		: QObject::tr("No password is saved for %1. Enter the password of %2 to connect.").arg(device.name, device.user), &dialog);
	text->setWordWrap(true);
	text->setMinimumWidth(340);
	layout->addWidget(text);
	auto *edit = new QLineEdit(&dialog);
	edit->setObjectName(QStringLiteral("promptPassword"));
	edit->setAccessibleName(QObject::tr("Password"));
	edit->setEchoMode(QLineEdit::Password);
	layout->addWidget(edit);
	auto *keep = new QCheckBox(QObject::tr("Remember it"), &dialog);
	keep->setObjectName(QStringLiteral("promptRemember"));
	keep->setChecked(true);
	layout->addWidget(keep);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Connect"));
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	edit->setFocus();
	if (dialog.exec() != QDialog::Accepted)
		return false;
	*password = edit->text();
	*remember = keep->isChecked() && !edit->text().isEmpty();
	return true;
}

FailurePanel::FailurePanel(QWidget *parent) : QFrame(parent)
{
	setObjectName(QStringLiteral("failurePanel"));
	setAutoFillBackground(true);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(22, 18, 22, 18);
	layout->setSpacing(10);
	m_title = new QLabel(this);
	m_title->setObjectName(QStringLiteral("failureTitle"));
	QFont font = m_title->font();
	font.setPointSizeF(font.pointSizeF() * 1.25);
	font.setWeight(QFont::DemiBold);
	m_title->setFont(font);
	m_message = new QLabel(this);
	m_message->setObjectName(QStringLiteral("failureMessage"));
	m_message->setWordWrap(true);
	m_message->setMinimumWidth(320);
	m_message->setMaximumWidth(420);
	m_password = new QLineEdit(this);
	m_password->setObjectName(QStringLiteral("failurePassword"));
	m_password->setAccessibleName(tr("Password"));
	m_password->setEchoMode(QLineEdit::Password);
	m_remember = new QCheckBox(tr("Remember it"), this);
	m_remember->setObjectName(QStringLiteral("failureRemember"));
	m_remember->setChecked(true);
	m_retry = new QPushButton(this);
	m_retry->setObjectName(QStringLiteral("failureRetry"));
	m_retry->setProperty("role", QStringLiteral("primary"));
	layout->addWidget(m_title);
	layout->addWidget(m_message);
	layout->addWidget(m_password);
	layout->addWidget(m_remember);
	auto *row = new QHBoxLayout;
	row->addStretch(1);
	row->addWidget(m_retry);
	layout->addLayout(row);
	const auto go = [this] {
		if (m_login && !m_password->text().isEmpty())
			emit passwordEntered(m_password->text(), m_remember->isChecked());
		else
			emit retryRequested();
	};
	connect(m_retry, &QPushButton::clicked, this, go);
	connect(m_password, &QLineEdit::returnPressed, this, go);
	hide();
}

void FailurePanel::showFailure(const QString &message, bool loginRefused, const QString &user, bool passwordMissing)
{
	m_login = loginRefused;
	m_title->setText(!loginRefused ? tr("Could not connect") : passwordMissing ? tr("Password") : tr("The login was refused"));
	m_message->setText(!loginRefused ? message
		: passwordMissing ? tr("%1. Enter it to connect.").arg(message)
		: user.isEmpty() ? tr("%1. Enter the password to try again.").arg(message)
		                 : tr("%1. Enter the password of %2 to try again.").arg(message, user));
	m_password->clear();
	m_password->setVisible(loginRefused);
	m_remember->setVisible(loginRefused);
	m_retry->setText(loginRefused ? tr("Connect") : tr("Try Again"));
	adjustSize();
	place();
	show();
	raise();
	if (loginRefused)
		m_password->setFocus();
}

void FailurePanel::place()
{
	if (const QWidget *around = parentWidget())
		move((around->width() - width()) / 2, (around->height() - height()) / 2);
}
