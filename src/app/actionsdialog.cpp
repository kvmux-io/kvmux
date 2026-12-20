// SPDX-License-Identifier: Apache-2.0
#include "actionsdialog.h"

#include "core/actionrunner.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

using namespace kvmux;

namespace {

// One action's settings. The rows follow the kind.
class ActionEdit : public QDialog {
public:
	ActionEdit(const DeviceAction &action, bool isNew, QWidget *parent) : QDialog(parent), m_action(action)
	{
		setWindowTitle(isNew ? tr("Add Action") : tr("Edit Action"));
		m_form = new QFormLayout(this);
		m_form->setContentsMargins(20, 18, 20, 16);
		m_form->setHorizontalSpacing(14);
		m_form->setVerticalSpacing(10);
		m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

		m_name = new QLineEdit(action.name, this);
		m_name->setObjectName(QStringLiteral("actionName"));
		m_name->setPlaceholderText(tr("For example: Power Cycle"));
		m_form->addRow(tr("Name"), m_name);

		m_kind = new QComboBox(this);
		m_kind->setObjectName(QStringLiteral("actionKind"));
		m_kind->addItem(tr("Web request"), QStringLiteral("http"));
		m_kind->addItem(tr("Command on this computer"), QStringLiteral("command"));
		m_kind->setCurrentIndex(qMax(0, m_kind->findData(action.kind)));
		m_form->addRow(tr("Kind"), m_kind);

		m_method = new QComboBox(this);
		m_method->setObjectName(QStringLiteral("actionMethod"));
		m_method->addItems({QStringLiteral("GET"), QStringLiteral("POST"), QStringLiteral("PUT")});
		m_method->setCurrentIndex(qMax(0, m_method->findText(action.method.toUpper())));
		m_form->addRow(tr("Method"), m_method);

		m_target = new QLineEdit(action.target, this);
		m_target->setObjectName(QStringLiteral("actionTarget"));
		m_target->setMinimumWidth(380);
		m_form->addRow(tr("Address"), m_target);

		m_headers = new QPlainTextEdit(action.headers, this);
		m_headers->setObjectName(QStringLiteral("actionHeaders"));
		m_headers->setPlaceholderText(tr("One a line, for example: Authorization: Bearer abc"));
		m_headers->setFixedHeight(64);
		m_headers->setTabChangesFocus(true);
		m_form->addRow(tr("Headers"), m_headers);

		m_body = new QPlainTextEdit(action.body, this);
		m_body->setObjectName(QStringLiteral("actionBody"));
		m_body->setPlaceholderText(tr("Sent with POST and PUT"));
		m_body->setFixedHeight(64);
		m_body->setTabChangesFocus(true);
		m_form->addRow(tr("Body"), m_body);

		m_note = new QLabel(this);
		m_note->setObjectName(QStringLiteral("hint"));
		m_note->setWordWrap(true);
		m_form->addRow(QString(), m_note);

		m_confirm = new QCheckBox(tr("Ask before it runs"), this);
		m_confirm->setObjectName(QStringLiteral("actionConfirm"));
		m_confirm->setChecked(action.confirm);
		m_form->addRow(QString(), m_confirm);
		m_agents = new QCheckBox(tr("Agents may run it"), this);
		m_agents->setObjectName(QStringLiteral("actionAgents"));
		m_agents->setChecked(action.agents);
		m_form->addRow(QString(), m_agents);

		auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
		buttons->button(QDialogButtonBox::Ok)->setText(isNew ? tr("Add") : tr("Save"));
		connect(buttons, &QDialogButtonBox::accepted, this, &ActionEdit::accept);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		m_form->addRow(buttons);

		connect(m_kind, &QComboBox::currentIndexChanged, this, &ActionEdit::kindChanged);
		connect(m_method, &QComboBox::currentIndexChanged, this, &ActionEdit::kindChanged);
		kindChanged();
	}

	DeviceAction action() const { return m_action; }

	void accept() override
	{
		if (m_name->text().trimmed().isEmpty() || m_target->text().trimmed().isEmpty()) {
			QMessageBox::warning(this, windowTitle(), tr("An action needs a name and %1.").arg(m_kind->currentData().toString() == QLatin1String("http") ? tr("an address") : tr("a command")));
			return;
		}
		m_action.name = m_name->text().trimmed();
		m_action.kind = m_kind->currentData().toString();
		m_action.method = m_method->currentText();
		m_action.target = m_target->text().trimmed();
		m_action.headers = m_headers->toPlainText().trimmed();
		m_action.body = m_body->toPlainText();
		m_action.confirm = m_confirm->isChecked();
		m_action.agents = m_agents->isChecked();
		QDialog::accept();
	}

private:
	void kindChanged()
	{
		const bool http = m_kind->currentData().toString() == QLatin1String("http");
		m_form->setRowVisible(m_method, http);
		m_form->setRowVisible(m_headers, http);
		m_form->setRowVisible(m_body, http && m_method->currentText() != QLatin1String("GET"));
		if (auto *label = qobject_cast<QLabel *>(m_form->labelForField(m_target)))
			label->setText(http ? tr("Address") : tr("Command"));
		m_target->setPlaceholderText(http ? QStringLiteral("http://switch.example/port/3") : tr("The program and its arguments"));
		m_note->setText(http
			? tr("{host} stands for the host of the device's address, {name} for its name. All of this is kept in the device list as plain text, a token in a header too.")
			: tr("Run without a shell, so no pipes or redirections. {host} stands for the host of the device's address, {name} for its name."));
		adjustSize();
	}

	DeviceAction m_action;
	QFormLayout *m_form = nullptr;
	QLineEdit *m_name = nullptr, *m_target = nullptr;
	QComboBox *m_kind = nullptr, *m_method = nullptr;
	QPlainTextEdit *m_headers = nullptr, *m_body = nullptr;
	QLabel *m_note = nullptr;
	QCheckBox *m_confirm = nullptr, *m_agents = nullptr;
};

} // namespace

ActionsDialog::ActionsDialog(const DeviceConfig &device, QWidget *parent) : QDialog(parent), m_device(device)
{
	setWindowTitle(tr("Actions - %1").arg(device.name.isEmpty() ? tr("new device") : device.name));
	resize(520, 380);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(20, 18, 20, 16);
	layout->setSpacing(10);

	auto *intro = new QLabel(tr("What else belongs to this machine: a network socket that powers it, a switch in front of it. Each action is a web request or a command, and appears in the device's menus."), this);
	intro->setObjectName(QStringLiteral("hint"));
	intro->setWordWrap(true);
	layout->addWidget(intro);

	m_list = new QListWidget(this);
	m_list->setObjectName(QStringLiteral("actionList"));
	m_list->setAccessibleName(tr("Actions"));
	m_list->setSpacing(3);
	layout->addWidget(m_list, 1);

	auto *row = new QHBoxLayout;
	auto *add = new QPushButton(tr("Add..."), this);
	add->setObjectName(QStringLiteral("actionAdd"));
	m_edit = new QPushButton(tr("Edit..."), this);
	m_edit->setObjectName(QStringLiteral("actionEdit"));
	m_remove = new QPushButton(tr("Remove"), this);
	m_remove->setObjectName(QStringLiteral("actionRemove"));
	m_run = new QPushButton(tr("Run Now"), this);
	m_run->setObjectName(QStringLiteral("actionRun"));
	row->addWidget(add);
	row->addWidget(m_edit);
	row->addWidget(m_remove);
	row->addStretch(1);
	row->addWidget(m_run);
	layout->addLayout(row);

	auto *status = new QLabel(this);
	status->setObjectName(QStringLiteral("actionStatus"));
	status->setWordWrap(true);
	layout->addWidget(status);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	connect(add, &QPushButton::clicked, this, [this] { edit(-1); });
	connect(m_edit, &QPushButton::clicked, this, [this] { edit(m_list->currentRow()); });
	connect(m_list, &QListWidget::itemActivated, this, [this] { edit(m_list->currentRow()); });
	connect(m_remove, &QPushButton::clicked, this, [this] {
		const int row = m_list->currentRow();
		if (row >= 0 && row < m_device.actions.size()) {
			m_device.actions.removeAt(row);
			showList();
		}
	});
	connect(m_run, &QPushButton::clicked, this, [this, status] {
		const int row = m_list->currentRow();
		if (row < 0 || row >= m_device.actions.size())
			return;
		status->setText(tr("Running..."));
		runDeviceAction(this, m_device, m_device.actions.at(row), [status = QPointer<QLabel>(status)](const QString &message) {
			if (status)
				status->setText(message);
		});
	});
	connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
		m_edit->setEnabled(row >= 0);
		m_remove->setEnabled(row >= 0);
		m_run->setEnabled(row >= 0);
	});
	showList();
}

void ActionsDialog::showList()
{
	const int row = m_list->currentRow();
	m_list->clear();
	for (const DeviceAction &action : m_device.actions) {
		QString what = action.kind == QLatin1String("http") ? QStringLiteral("%1 %2").arg(action.method, action.target) : action.target;
		if (action.agents)
			what += tr("  (agents too)");
		m_list->addItem(QStringLiteral("%1\n%2").arg(action.name, what));
	}
	m_list->setCurrentRow(qMin(row, m_list->count() - 1));
	const bool any = m_list->currentRow() >= 0;
	m_edit->setEnabled(any);
	m_remove->setEnabled(any);
	m_run->setEnabled(any);
}

void ActionsDialog::edit(int row)
{
	const bool isNew = row < 0 || row >= m_device.actions.size();
	ActionEdit dialog(isNew ? DeviceAction() : m_device.actions.at(row), isNew, this);
	if (dialog.exec() != QDialog::Accepted)
		return;
	if (isNew) {
		m_device.actions.append(dialog.action());
		row = int(m_device.actions.size()) - 1;
	} else {
		m_device.actions[row] = dialog.action();
	}
	showList();
	m_list->setCurrentRow(row);
}

void runDeviceAction(QWidget *window, const DeviceConfig &device, const DeviceAction &action, std::function<void(const QString &message)> say)
{
	if (action.confirm && QMessageBox::question(window, window->windowTitle(), QObject::tr("Run \"%1\" for %2?").arg(action.name, device.name))
			!= QMessageBox::Yes) {
		say({});
		return;
	}
	auto *runner = new ActionRunner(window);
	const QPointer<QWidget> asked(window);
	const QString name = action.name;
	runner->run(device, action, [runner, asked, name, say](bool ok, const QString &message) {
		runner->deleteLater();
		if (!asked)
			return;
		say(QStringLiteral("%1: %2").arg(name, message));
		if (!ok)
			QMessageBox::warning(asked, asked->windowTitle(), QObject::tr("\"%1\" did not work.\n%2").arg(name, message));
	});
}
