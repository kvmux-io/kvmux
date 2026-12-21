// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QListWidget>

// The list of devices. It is Qt's own list with its own dragging; only the picture that follows
// the pointer is made here: a small card with the device's name, in the place of a copy of the
// whole row, which Qt on Windows shows too large on a scaled display.
class DeviceList : public QListWidget {
public:
	using QListWidget::QListWidget;

protected:
	void startDrag(Qt::DropActions supportedActions) override;
};
