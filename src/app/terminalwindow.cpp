// SPDX-License-Identifier: Apache-2.0
#include "terminalwindow.h"

#include "certificateprompt.h"
#include "controlbanner.h"
#include "devicepage.h"
#include "fullscreenbar.h"
#include "noticebar.h"
#include "passwordprompt.h"
#include "terminalview.h"

#include <QApplication>
#include <QEvent>
#include <QLabel>
#include <QMenuBar>
#include <QSettings>
#include <QStatusBar>

using namespace kvmux;

TerminalWindow::TerminalWindow(Session *session, QWidget *parent)
	: SessionWindowBase(parent), m_session(session), m_device(session->device()), m_terminal(session->terminal())
{
	setAttribute(Qt::WA_DeleteOnClose);
	setWindowTitle(QStringLiteral("%1 - kvmux").arg(m_device->config().name));

	m_view = new TerminalView(m_terminal, this);
	m_view->setObjectName(QStringLiteral("terminalView"));
	setCentralWidget(m_view);
	m_notice = new NoticeBar(m_view, true); // over the top of the screen
	m_view->setFocus();

	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("sessionStatus"));
	statusBar()->addWidget(m_status, 1);
	buildMenus();

	QList<QMenu *> menus;
	for (const QAction *action : menuBar()->actions()) {
		if (action->menu())
			menus.append(action->menu());
	}
	m_bar = new FullScreenBar(m_device->config().name, menus, this, false);
	m_bar->setEdge(Qt::Edge(QSettings().value(QStringLiteral("fullScreen/barEdge"), int(Qt::TopEdge)).toInt()));
	connect(m_bar, &FullScreenBar::exitFullScreenRequested, this, &TerminalWindow::toggleFullScreen);
	connect(m_view, &TerminalView::pointerMoved, this, [this](const QPointF &position) {
		if (isFullScreen())
			m_bar->pointerAt(position);
	});

	connect(m_device, &Device::stateChanged, this, &TerminalWindow::updateStatus);
	connect(m_device, &Device::stateChanged, this, &SessionWindowBase::stateChanged);
	connect(m_terminal, &Terminal::sizeChanged, this, &TerminalWindow::updateStatus);
	// What the machine calls its window (a shell puts the folder there), before the device's name.
	connect(m_terminal, &Terminal::titleChanged, this, [this](const QString &title) {
		setWindowTitle(title.isEmpty() ? QStringLiteral("%1 - kvmux").arg(m_device->config().name)
									   : QStringLiteral("%1 - %2 - kvmux").arg(title, m_device->config().name));
	});
	connect(m_terminal, &Terminal::bell, this, [this] { QApplication::alert(this); });

	m_failure = new FailurePanel(m_view);
	connect(m_failure, &FailurePanel::retryRequested, this, &TerminalWindow::reconnect);
	connect(m_failure, &FailurePanel::passwordEntered, this, [this](const QString &password, bool remember) {
		m_device->setPassword(password);
		if (remember)
			emit passwordToRemember(m_session->id(), password);
		reconnect();
	});
	connect(m_device, &Device::stateChanged, this, &TerminalWindow::updateFailure);
	// Queued: the question must not open in the middle of the failing connection.
	connect(m_device, &Device::certificateRejected, this, &TerminalWindow::askAboutCertificate, Qt::QueuedConnection);

	m_banner = new ControlBanner(m_view);
	m_view->installEventFilter(this); // to keep the banner and the panel in their places
	connect(m_banner, &ControlBanner::takeControlRequested, this, [this] {
		m_session->setControl(Session::Control::Person);
		m_view->setFocus();
	});
	connect(m_banner, &ControlBanner::giveControlRequested, this, [this] { m_session->setControl(Session::Control::Agent); });
	connect(session, &Session::changed, this, &TerminalWindow::updateControl);

	// A window that holds the screen as it is, or the usual 100 by 30 characters for a new one.
	const bool fresh = m_terminal->columns() == 80 && m_terminal->rows() == 24 && m_terminal->keptLines() == 0;
	const QSize cells = m_view->sizeForCells(fresh ? 100 : m_terminal->columns(), fresh ? 30 : m_terminal->rows());
	resize(cells.width(), cells.height() + menuBar()->sizeHint().height() + statusBar()->sizeHint().height());

	session->setPersonAttached(true);
	updateControl();
	updateFailure();
}

TerminalWindow::~TerminalWindow()
{
	if (!m_session)
		return;
	// The session can live on, for an agent: it must not call into a window that is going.
	m_session->disconnect(this);
	m_device->disconnect(this);
	m_terminal->disconnect(this);
	m_session->setPersonAttached(false);
}

void TerminalWindow::buildMenus()
{
	// No "&" accelerators: Alt belongs to the machine.
	QMenu *session = menuBar()->addMenu(tr("Session"));
	session->setObjectName(QStringLiteral("sessionMenu"));
	QAction *again = session->addAction(tr("Reconnect"), this, &TerminalWindow::reconnect);
	again->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
	m_giveControl = session->addAction(tr("Give Control Back to the Agent"), this, [this] { m_session->setControl(Session::Control::Agent); });
	m_giveControl->setEnabled(false);
	session->addSeparator();
	QAction *closeWindow = session->addAction(tr("Close"), this, &TerminalWindow::close);
	closeWindow->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W));

	// Control+C is the machine's (it stops a program there), so copying has Shift with it, as
	// in other terminals. A Mac's Command key is free for both.
	QMenu *edit = menuBar()->addMenu(tr("Edit"));
	edit->setObjectName(QStringLiteral("editMenu"));
	m_copy = edit->addAction(tr("Copy"), m_view, &TerminalView::copySelection);
	m_copy->setObjectName(QStringLiteral("copy"));
	m_copy->setEnabled(false);
	QAction *paste = edit->addAction(tr("Paste"), m_view, &TerminalView::paste);
	paste->setObjectName(QStringLiteral("paste"));
	QAction *all = edit->addAction(tr("Select All"), m_view, &TerminalView::selectAll);
#ifdef Q_OS_MACOS
	m_copy->setShortcut(QKeySequence::Copy);
	paste->setShortcut(QKeySequence::Paste);
	all->setShortcut(QKeySequence::SelectAll);
#else
	m_copy->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
	paste->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
	all->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A));
#endif
	connect(m_view, &TerminalView::selectionChanged, this, [this] { m_copy->setEnabled(m_view->hasSelection()); });

	// The device's own actions, as saved when the session opened.
	if (!m_device->config().actions.isEmpty()) {
		QMenu *actions = menuBar()->addMenu(tr("Actions"));
		actions->setObjectName(QStringLiteral("actionsMenu"));
		for (const DeviceAction &action : m_device->config().actions) {
			actions->addAction(action.name, this, [this, action] {
				statusBar()->showMessage(tr("%1: running...").arg(action.name));
				runDeviceAction(this, m_device->config(), action, [this](const QString &message) { statusBar()->showMessage(message, 8000); });
			});
		}
	}

	QMenu *view = menuBar()->addMenu(tr("View"));
	view->setObjectName(QStringLiteral("viewMenu"));
	QAction *fullScreen = view->addAction(tr("Full Screen"), this, &TerminalWindow::toggleFullScreen);
	fullScreen->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Return));
	view->addSeparator();
	QAction *larger = view->addAction(tr("Larger Text"), this, [this] { m_view->setFontPointSize(m_view->fontPointSize() + 1); });
	QAction *smaller = view->addAction(tr("Smaller Text"), this, [this] { m_view->setFontPointSize(m_view->fontPointSize() - 1); });
	QAction *usual = view->addAction(tr("Usual Text Size"), this, [this] { m_view->setFontPointSize(11); });
#ifdef Q_OS_MACOS
	larger->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Plus));
	smaller->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
	usual->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
#else
	// With Control alone, as other terminals have them. One key press must fit one of an action's
	// combinations only, or Qt takes it for a conflict and does nothing. A sign that needs Shift
	// arrives without Shift in its combination: Ctrl+Shift+= is Ctrl++, and Ctrl+Shift+- is
	// Ctrl+_ or Ctrl+Shift+-. Windows keeps Ctrl+Shift+0 to itself, so the zero has no such twin.
	larger->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::Key_Equal)});
	smaller->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Minus), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Minus)});
	usual->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_0));
#endif
}

bool TerminalWindow::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_view && event->type() == QEvent::Resize) {
		m_banner->place();
		m_failure->place();
	}
	return SessionWindowBase::eventFilter(watched, event);
}

// Who has control, in the banner, the menu and the keys.
void TerminalWindow::updateControl()
{
	const bool agentHere = m_session->agentAttached();
	const bool mine = m_session->control() == Session::Control::Person;
	m_view->setInputEnabled(mine);
	m_banner->setState(!agentHere ? ControlBanner::State::Hidden : mine ? ControlBanner::State::PersonHasControl : ControlBanner::State::AgentHasControl);
	m_banner->place();
	m_giveControl->setEnabled(agentHere && mine);
	updateStatus();
}

void TerminalWindow::updateStatus()
{
	QString text;
	switch (m_device->state()) {
	case Device::State::Disconnected: text = tr("Disconnected"); break;
	case Device::State::Connecting: text = tr("Connecting"); break;
	case Device::State::Connected: text = tr("Connected"); break;
	case Device::State::Failed: text = tr("Failed"); break;
	}
	// Not a failure yet: the device was saved without a password, and the question is on screen.
	if (m_device->state() == Device::State::Failed && m_device->loginRefused() && m_device->config().password.isEmpty())
		text = m_device->stateMessage();
	else if (!m_device->stateMessage().isEmpty() && m_device->stateMessage() != text)
		text += QStringLiteral(": ") + m_device->stateMessage();
	if (m_session->agentAttached())
		text += m_session->control() == Session::Control::Agent ? tr("   an agent has control") : tr("   you have control, an agent waits");
	text += tr("   %1 x %2 characters").arg(m_terminal->columns()).arg(m_terminal->rows());
	m_status->setText(text);
}

void TerminalWindow::updateFailure()
{
	if (m_device->state() != Device::State::Failed) {
		const bool hadFocus = m_failure->isAncestorOf(focusWidget());
		m_failure->hide();
		if (hadFocus)
			m_view->setFocus();
		return;
	}
	if (m_askingAboutCertificate)
		return; // the question is the next step; the panel comes if the answer is no
	m_failure->showFailure(m_device->stateMessage(), m_device->loginRefused(), m_device->config().user, m_device->config().password.isEmpty());
}

void TerminalWindow::askAboutCertificate(const QByteArray &sha256, const QString &details)
{
	if (sha256.isEmpty())
		return; // nothing to trust; the status line says what failed
	const bool changed = !m_device->config().tlsFingerprint.isEmpty();
	m_askingAboutCertificate = true;
	m_failure->hide();
	const bool hostKey = m_device->config().driver == QLatin1String("ssh");
	m_notice->ask(certificateQuestion(m_device->config().name, changed, details, hostKey), {
		{tr("Cancel"), {}, [this] {
			m_askingAboutCertificate = false;
			updateFailure();
		}, true},
		{hostKey ? tr("Trust This Key") : tr("Trust This Certificate"), QStringLiteral("primary"), [this, sha256] {
			m_askingAboutCertificate = false;
			m_device->trustCertificate(sha256);
			emit configChanged(m_device->config());
			m_device->open();
		}},
	}, true);
}

void TerminalWindow::reconnect()
{
	m_device->close();
	m_device->open();
}

void TerminalWindow::toggleFullScreen()
{
	const bool entering = !isFullScreen();
	menuBar()->setVisible(!entering);
	statusBar()->setVisible(!entering);
	m_bar->dismiss();
	if (entering)
		showFullScreen();
	else
		showNormal();
	m_view->setFocus();
}
