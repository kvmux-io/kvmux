// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QObject>

#include <functional>

class QNetworkAccessManager;

namespace kvmux {

// Runs the actions of devices (DeviceAction): a web request, or a command on this computer.
// run() returns at once; the answer comes later, on this thread.
class ActionRunner : public QObject {
	Q_OBJECT
public:
	explicit ActionRunner(QObject *parent = nullptr);

	// ok: the request was answered with success (2xx), or the command ended with 0. message
	// says what came back, for a person: short, one line when it can be.
	using Done = std::function<void(bool ok, const QString &message)>;
	void run(const DeviceConfig &device, const DeviceAction &action, Done done);

	// text with {host} and {name} filled in from the device.
	static QString filled(const QString &text, const DeviceConfig &device);

private:
	QNetworkAccessManager *m_network = nullptr;
};

} // namespace kvmux
