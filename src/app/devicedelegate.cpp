// SPDX-License-Identifier: Apache-2.0
#include "devicedelegate.h"

#include <QAbstractItemView>

#include "theme.h"

#include "core/driverregistry.h"

#include <QPainter>
#include <QPainterPath>

namespace {

// The marks of Proxmox and GL.iNet as outlines in a square of 24 units: moves, lines and curves
// only (M, L, C, Z with absolute numbers). The outlines come from Simple Icons (CC0 1.0); the
// marks themselves stay their owners' trademarks, and are shown only to say what a device is.
const char kProxmoxMark[] =
	"M 4.928 1.825 C 3.838 2.378 3.838 2.465 4.858 3.605 C 10.513 9.9 11.862 11.387 11.965 11.387 C 12.104 11.404 "
	"19.936 2.845 20.023 2.586 C 20.057 2.516 19.815 2.274 19.504 2.05 C 19.089 1.738 18.64 1.617 17.792 1.583 C "
	"16.202 1.479 15.648 1.825 13.677 4.038 C 12.778 5.041 12.017 5.871 12.017 5.871 C 12 5.871 11.257 5.058 10.375 "
	"4.073 C 9.493 3.088 8.473 2.1 8.127 1.91 C 7.331 1.46 5.706 1.426 4.927 1.824 Z M 1.297 4.367 C 0.45 4.695 0 "
	"5.007 0 5.248 C 0 5.369 1.331 6.926 2.94 8.707 C 4.565 10.487 5.879 11.975 5.879 12.009 C 5.879 12.044 4.548 "
	"13.531 2.939 15.312 C 1.314 17.11 0.017 18.683 0.035 18.822 C 0.121 19.289 1.539 19.877 2.576 19.877 C 4.254 "
	"19.859 4.634 19.565 8.179 15.675 C 9.959 13.721 11.412 12.061 11.412 12.009 C 11.412 11.94 9.977 10.315 8.213 "
	"8.379 C 5.913 5.871 4.79 4.747 4.253 4.505 C 3.441 4.107 2.127 4.038 1.297 4.367 Z M 19.764 4.487 C 19.262 "
	"4.747 18 5.992 15.821 8.378 C 14.058 10.315 12.622 11.94 12.622 12.009 C 12.622 12.079 14.075 13.721 15.856 "
	"15.675 C 19.4 19.565 19.781 19.859 21.458 19.877 C 22.496 19.877 23.913 19.289 24 18.822 C 24.017 18.666 22.72 "
	"17.11 21.095 15.329 C 19.487 13.549 18.155 12.044 18.155 12.009 C 18.155 11.975 19.487 10.47 21.095 8.689 C "
	"22.72 6.91 24.017 5.352 24 5.214 C 23.913 4.764 22.634 4.246 21.527 4.176 C 20.732 4.142 20.317 4.211 19.764 "
	"4.488 Z M 7.954 16.973 C 5.81 19.342 4.046 21.347 4.011 21.433 C 3.977 21.503 4.219 21.745 4.531 21.97 C 4.945 "
	"22.281 5.395 22.402 6.242 22.437 C 7.816 22.54 8.403 22.177 10.392 19.929 C 11.256 18.961 12 18.149 12.017 "
	"18.149 C 12.034 18.149 12.778 18.961 13.66 19.947 C 15.683 22.195 16.219 22.523 17.792 22.437 C 18.64 22.402 "
	"19.089 22.281 19.504 21.97 C 19.815 21.745 20.057 21.503 20.023 21.434 C 19.936 21.174 12.103 12.615 11.965 "
	"12.633 C 11.896 12.633 10.098 14.587 7.954 16.973 Z";
const char kGlinetMark[] =
	"M 12.242 8.576 C 11.627 8.576 11.023 8.738 10.49 9.045 L 10.414 9.092 C 10.346 9.13 10.333 9.224 10.389 9.275 "
	"L 10.637 9.523 C 10.675 9.562 10.735 9.571 10.777 9.541 C 11.221 9.284 11.724 9.149 12.236 9.148 C 12.749 "
	"9.148 13.253 9.285 13.697 9.541 L 13.701 9.541 C 13.748 9.567 13.808 9.558 13.842 9.523 L 14.094 9.275 C 14.12 "
	"9.25 14.133 9.213 14.128 9.177 C 14.123 9.141 14.101 9.109 14.068 9.092 L 13.988 9.045 C 13.458 8.738 12.855 "
	"8.576 12.242 8.576 Z M 12.236 9.588 C 11.861 9.588 11.489 9.682 11.16 9.861 C 11.13 9.879 11.11 9.91 11.105 "
	"9.945 C 11.105 9.971 11.114 10.002 11.131 10.019 L 11.404 10.293 C 11.438 10.327 11.494 10.34 11.537 10.318 C "
	"11.755 10.217 11.992 10.164 12.232 10.164 C 12.476 10.164 12.716 10.22 12.933 10.318 C 12.98 10.34 13.03 "
	"10.327 13.064 10.293 L 13.33 10.027 C 13.351 10.006 13.359 9.975 13.359 9.945 L 13.359 9.937 C 13.364 9.912 "
	"13.346 9.882 13.316 9.865 C 12.985 9.684 12.614 9.589 12.236 9.588 Z M 12.246 10.711 C 11.994 10.711 11.807 "
	"10.898 11.807 11.15 C 11.807 11.398 11.989 11.586 12.232 11.586 C 12.365 11.586 12.485 11.538 12.566 11.453 C "
	"12.644 11.372 12.686 11.263 12.682 11.15 C 12.677 10.894 12.494 10.711 12.246 10.711 Z M 2.477 11.057 C 1.004 "
	"11.057 0.004 11.941 -0 13.256 C -0 13.896 0.235 14.477 0.644 14.844 C 1.071 15.224 1.632 15.406 2.353 15.406 C "
	"2.926 15.406 3.415 15.284 3.726 15.182 L 3.783 15.164 C 3.8 15.159 3.812 15.143 3.812 15.125 L 3.812 13.055 C "
	"3.821 13.025 3.805 13.008 3.779 13.008 L 2.178 13.008 C 2.166 13.007 2.155 13.011 2.147 13.02 C 2.138 13.028 "
	"2.134 13.039 2.135 13.051 L 2.135 13.627 C 2.135 13.653 2.152 13.67 2.178 13.67 L 3.014 13.67 L 3.014 14.66 C "
	"2.873 14.703 2.651 14.728 2.394 14.728 C 1.442 14.728 0.85 14.153 0.85 13.23 C 0.85 12.308 1.468 11.734 2.463 "
	"11.734 C 2.915 11.734 3.185 11.822 3.373 11.898 L 3.463 11.936 C 3.474 11.94 3.485 11.94 3.496 11.936 C 3.509 "
	"11.931 3.513 11.923 3.518 11.91 L 3.701 11.334 C 3.71 11.313 3.697 11.292 3.68 11.283 L 3.611 11.252 C 3.398 "
	"11.158 2.989 11.057 2.477 11.057 Z M 5.371 11.096 C 5.345 11.096 5.328 11.111 5.328 11.137 L 5.328 15.318 C "
	"5.328 15.344 5.345 15.359 5.371 15.359 L 7.959 15.359 C 7.985 15.359 8.002 15.344 8.002 15.318 L 8.002 14.721 "
	"C 8.002 14.704 7.985 14.682 7.959 14.682 L 6.148 14.682 L 6.148 11.137 C 6.148 11.111 6.131 11.096 6.105 "
	"11.096 Z M 13.881 11.1 C 13.869 11.099 13.858 11.103 13.85 11.111 C 13.842 11.12 13.837 11.131 13.838 11.143 L "
	"13.838 15.322 C 13.838 15.348 13.855 15.365 13.881 15.365 L 14.58 15.365 C 14.592 15.366 14.603 15.362 14.611 "
	"15.353 C 14.619 15.345 14.624 15.334 14.623 15.322 L 14.623 13.523 C 14.623 13.075 14.62 12.712 14.607 12.375 "
	"C 14.761 12.64 14.947 12.934 15.174 13.268 L 16.574 15.348 C 16.582 15.359 16.595 15.366 16.609 15.365 L "
	"17.309 15.365 C 17.32 15.366 17.332 15.362 17.34 15.353 C 17.348 15.345 17.352 15.334 17.352 15.322 L 17.352 "
	"11.143 C 17.352 11.131 17.348 11.12 17.34 11.111 C 17.332 11.103 17.32 11.099 17.309 11.1 L 16.609 11.1 C "
	"16.598 11.099 16.586 11.103 16.578 11.111 C 16.57 11.12 16.566 11.131 16.566 11.143 L 16.566 12.904 C 16.566 "
	"13.246 16.571 13.613 16.588 14.002 C 16.438 13.741 16.268 13.473 16.076 13.191 L 14.662 11.115 C 14.654 11.102 "
	"14.642 11.1 14.629 11.1 Z M 23.129 11.377 L 22.402 11.557 C 22.383 11.562 22.369 11.58 22.369 11.6 L 22.369 "
	"12.23 L 21.93 12.23 C 21.918 12.23 21.907 12.234 21.899 12.242 C 21.89 12.251 21.886 12.262 21.887 12.273 L "
	"21.887 12.832 C 21.887 12.858 21.904 12.875 21.93 12.875 L 22.373 12.875 L 22.373 14.326 C 22.373 14.727 "
	"22.454 14.998 22.625 15.16 C 22.787 15.331 23.031 15.42 23.334 15.42 C 23.552 15.42 23.748 15.391 23.885 15.34 "
	"L 23.939 15.318 C 23.956 15.31 23.971 15.292 23.967 15.275 L 23.932 14.725 C 23.932 14.712 23.923 14.698 "
	"23.914 14.693 C 23.906 14.685 23.894 14.686 23.881 14.686 L 23.777 14.711 C 23.722 14.724 23.623 14.74 23.482 "
	"14.74 C 23.333 14.74 23.189 14.706 23.189 14.301 L 23.189 12.867 L 23.957 12.867 C 23.969 12.868 23.98 12.864 "
	"23.988 12.855 C 23.996 12.847 24.001 12.836 24 12.824 L 24 12.266 C 23.993 12.245 23.974 12.232 23.953 12.23 L "
	"23.184 12.23 L 23.184 11.42 C 23.184 11.407 23.181 11.393 23.168 11.385 C 23.16 11.376 23.142 11.373 23.129 "
	"11.377 Z M 19.9 12.166 C 18.965 12.166 18.312 12.857 18.312 13.844 C 18.312 14.804 18.967 15.424 19.975 15.424 "
	"C 20.5 15.424 20.858 15.322 21.062 15.236 L 21.127 15.211 C 21.148 15.202 21.157 15.181 21.152 15.16 L 21.016 "
	"14.625 C 21.012 14.614 21.004 14.605 20.994 14.6 C 20.981 14.595 20.97 14.595 20.961 14.6 L 20.865 14.639 C "
	"20.682 14.711 20.456 14.779 20.055 14.779 C 19.798 14.779 19.2 14.702 19.123 14.023 L 21.25 14.023 C 21.271 "
	"14.023 21.289 14.007 21.293 13.986 L 21.307 13.891 C 21.318 13.813 21.323 13.735 21.322 13.656 C 21.318 12.965 "
	"20.946 12.166 19.9 12.166 Z M 11.875 12.23 C 11.863 12.23 11.852 12.234 11.844 12.242 C 11.836 12.251 11.831 "
	"12.262 11.832 12.273 L 11.832 15.322 C 11.832 15.348 11.849 15.365 11.875 15.365 L 12.613 15.365 C 12.625 "
	"15.366 12.636 15.362 12.644 15.353 C 12.653 15.345 12.657 15.334 12.656 15.322 L 12.656 12.273 C 12.657 12.262 "
	"12.653 12.25 12.644 12.242 C 12.636 12.234 12.625 12.23 12.613 12.23 Z M 19.857 12.785 C 20.045 12.785 20.2 "
	"12.837 20.307 12.939 C 20.448 13.072 20.495 13.264 20.508 13.392 L 19.145 13.392 C 19.196 13.2 19.367 12.785 "
	"19.858 12.785 Z M 9.658 12.81 C 9.538 12.81 9.423 12.858 9.338 12.943 C 9.253 13.028 9.205 13.143 9.205 13.264 "
	"C 9.205 13.384 9.253 13.499 9.338 13.584 C 9.423 13.669 9.538 13.717 9.658 13.717 C 9.778 13.717 9.894 13.669 "
	"9.979 13.584 C 10.064 13.499 10.111 13.384 10.111 13.264 C 10.111 13.143 10.064 13.028 9.979 12.943 C 9.894 "
	"12.858 9.778 12.81 9.658 12.81 Z";

QPainterPath markPath(const char *text)
{
	QPainterPath path;
	path.setFillRule(Qt::OddEvenFill);
	const QList<QByteArray> words = QByteArray(text).split(' ');
	qsizetype at = 0;
	const auto number = [&] { return words.value(at++).toDouble(); };
	while (at < words.size()) {
		const char command = words.at(at++).at(0);
		if (command == 'M') {
			const qreal x = number(), y = number();
			path.moveTo(x, y);
		} else if (command == 'L') {
			const qreal x = number(), y = number();
			path.lineTo(x, y);
		} else if (command == 'C') {
			const qreal x1 = number(), y1 = number(), x2 = number(), y2 = number(), x = number(), y = number();
			path.cubicTo(x1, y1, x2, y2, x, y);
		} else {
			path.closeSubpath();
		}
	}
	return path;
}

} // namespace

// What kind of device a row is, in a square of 24 units: the mark people know it by.
void DeviceDelegate::paintKind(QPainter *painter, const QRectF &square, const QString &driver, const Theme::Colours &c)
{
	painter->save();
	painter->translate(square.topLeft());
	painter->scale(square.width() / 24.0, square.height() / 24.0);
	painter->setPen(Qt::NoPen);
	if (driver == QLatin1String("glkvm")) {
		static const QPainterPath mark = markPath(kGlinetMark);
		painter->setBrush(c.text);
		painter->drawPath(mark);
	} else if (driver == QLatin1String("proxmox")) {
		static const QPainterPath mark = markPath(kProxmoxMark);
		painter->setBrush(QColor(0xE5, 0x70, 0x00));
		painter->drawPath(mark);
	} else if (driver == QLatin1String("rdp")) {
		// Windows: four panes.
		painter->setBrush(QColor(0x00, 0x78, 0xD4));
		for (qreal x : {2.5, 12.6}) {
			for (qreal y : {2.5, 12.6})
				painter->drawRect(QRectF(x, y, 8.9, 8.9));
		}
	} else if (driver == QLatin1String("ssh")) {
		// A shell: a prompt on a screen.
		painter->setPen(QPen(c.secondary, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter->setBrush(Qt::NoBrush);
		painter->drawRoundedRect(QRectF(1.5, 4.5, 21, 15), 2.5, 2.5);
		painter->setPen(QPen(c.text, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter->drawPolyline(QPolygonF({QPointF(6, 9), QPointF(9.5, 12), QPointF(6, 15)}));
		painter->drawLine(QPointF(12, 15.2), QPointF(17, 15.2));
	} else {
		// VNC and SPICE have no one mark: their letters on a screen.
		const bool spice = driver == QLatin1String("spice");
		painter->setPen(QPen(c.secondary, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter->setBrush(Qt::NoBrush);
		painter->drawRoundedRect(QRectF(1.5, 4.5, 21, 15), 2.5, 2.5);
		QFont font = painter->font();
		font.setPixelSize(spice ? 6 : 8);
		font.setWeight(QFont::Bold);
		painter->setFont(font);
		painter->setPen(c.text);
		painter->drawText(QRectF(1.5, 4.5, 21, 15), Qt::AlignCenter, spice ? QStringLiteral("SPICE") : QStringLiteral("VNC"));
	}
	painter->restore();
}

QString DeviceDelegate::groupTitle(const QString &driver)
{
	if (driver == QLatin1String("glkvm"))
		return tr("GL.iNet KVMs");
	if (driver == QLatin1String("proxmox"))
		return tr("Proxmox");
	if (driver == QLatin1String("vnc"))
		return tr("VNC");
	if (driver == QLatin1String("spice"))
		return tr("SPICE");
	if (driver == QLatin1String("rdp"))
		return tr("Remote Desktop");
	if (driver == QLatin1String("ssh"))
		return tr("SSH");
	const kvmux::DriverRegistry::Driver *known = kvmux::DriverRegistry::instance().driver(driver);
	return known ? known->title : driver;
}

QRect DeviceDelegate::menuRect(const QRect &row, bool grid)
{
	if (grid)
		return QRect(row.right() - 6 - 28, row.bottom() - 8 - 40, 28, 40);
	return QRect(row.right() - 2 - 34, row.top() + 3, 34, row.height() - 6);
}

void DeviceDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const Theme::Colours &c = Theme::instance()->colours();
	const State state = State(index.data(StateRole).toInt());
	if (state != Hint && state != Header && option.widget && option.widget->property("grid").toBool()) {
		paintTile(painter, option, index);
		return;
	}
	const QRectF card = QRectF(option.rect).adjusted(2, 3, -2, -3);

	painter->save();
	painter->setRenderHint(QPainter::Antialiasing);

	if (state == Header) {
		// An arrow that says whether its devices show, the title, how many, and a line to the edge.
		const bool hovered = option.state & QStyle::State_MouseOver;
		const QPointF arrow(card.left() + 12, card.center().y());
		painter->setPen(QPen(hovered ? c.text : c.secondary, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		if (index.data(CollapsedRole).toBool())
			painter->drawPolyline(QPolygonF({arrow + QPointF(-2, -4), arrow + QPointF(2, 0), arrow + QPointF(-2, 4)}));
		else
			painter->drawPolyline(QPolygonF({arrow + QPointF(-4, -2), arrow + QPointF(0, 2), arrow + QPointF(4, -2)}));
		QFont titleFont = option.font;
		titleFont.setWeight(QFont::DemiBold);
		painter->setFont(titleFont);
		painter->setPen(hovered ? c.text : c.secondary);
		const QString title = index.data(NameRole).toString();
		qreal x = card.left() + 26;
		painter->drawText(QRectF(x, card.top(), card.width(), card.height()), Qt::AlignLeft | Qt::AlignVCenter, title);
		x += painter->fontMetrics().horizontalAdvance(title) + 8;
		QFont small = option.font;
		small.setPointSizeF(option.font.pointSizeF() - 0.5);
		painter->setFont(small);
		painter->setPen(c.secondary);
		const QString count = index.data(DetailRole).toString();
		painter->drawText(QRectF(x, card.top(), card.width(), card.height()), Qt::AlignLeft | Qt::AlignVCenter, count);
		x += painter->fontMetrics().horizontalAdvance(count) + 12;
		painter->setPen(QPen(c.border, 1));
		if (x < card.right() - 6)
			painter->drawLine(QPointF(x, card.center().y() + 0.5), QPointF(card.right() - 6, card.center().y() + 0.5));
		painter->restore();
		return;
	}

	if (state == Hint) {
		painter->setPen(c.secondary);
		painter->drawText(card, Qt::AlignCenter | Qt::TextWordWrap, index.data(Qt::DisplayRole).toString());
		painter->restore();
		return;
	}

	const bool selected = option.state & QStyle::State_Selected;
	// No hover while a row is being moved: the line between the rows says where it goes.
	const bool hovered = (option.state & QStyle::State_MouseOver) && !(option.widget && option.widget->property("moving").toBool());
	painter->setPen(QPen(selected ? c.accent : c.border, selected ? 1.5 : 1));
	painter->setBrush(hovered || selected ? c.raised : c.surface);
	painter->drawRoundedRect(card, 10, 10);

	QColor dot = c.faint;
	switch (state) {
	case Connecting: dot = c.warning; break;
	case Connected: dot = c.ok; break;
	case Failed: dot = c.danger; break;
	case Agent: dot = c.agent; break;
	default: break;
	}
	// On the left what kind of device it is, with its state as a dot at the corner.
	const QRectF kind(card.left() + 12, card.center().y() - 17, 34, 34);
	paintKind(painter, kind, index.data(TypeRole).toString(), c);
	painter->setPen(QPen(hovered || selected ? c.raised : c.surface, 2));
	painter->setBrush(dot);
	painter->drawEllipse(QPointF(kind.right() - 1, kind.bottom() - 2), 5, 5);

	// On the far right the three dots of the row's menu.
	const QRectF menu = QRectF(menuRect(option.rect));
	painter->setPen(Qt::NoPen);
	painter->setBrush(hovered || selected ? c.secondary : c.faint);
	for (int step = -1; step <= 1; ++step)
		painter->drawEllipse(QPointF(menu.center().x(), menu.center().y() + step * 6.0), 1.7, 1.7);

	QRectF text = card.adjusted(60, 9, -(menu.width() + 4), -9);
	// Before them, the screen of a device that is open.
	if (const QImage thumb = index.data(ThumbRole).value<QImage>(); !thumb.isNull()) {
		const qreal height = card.height() - 16;
		const QRectF frame(menu.left() - 2 - height * 16 / 9, card.top() + 8, height * 16 / 9, height);
		QSizeF fitted = QSizeF(thumb.size()).scaled(frame.size(), Qt::KeepAspectRatio);
		const QRectF picture(frame.center().x() - fitted.width() / 2, frame.center().y() - fitted.height() / 2, fitted.width(), fitted.height());
		QPainterPath clip;
		clip.addRoundedRect(picture, 5, 5);
		painter->save();
		painter->setClipPath(clip);
		painter->setRenderHint(QPainter::SmoothPixmapTransform);
		painter->drawImage(picture, thumb);
		painter->restore();
		painter->setPen(QPen(c.border, 1));
		painter->setBrush(Qt::NoBrush);
		painter->drawRoundedRect(picture, 5, 5);
		text.setRight(frame.left() - 12);
	}
	QFont nameFont = option.font;
	nameFont.setPointSizeF(option.font.pointSizeF() + 1.5);
	nameFont.setWeight(QFont::DemiBold);
	QFont small = option.font;
	small.setPointSizeF(option.font.pointSizeF() - 0.5);

	// On the right: what it is doing, in the colour of its dot.
	const QString stateText = index.data(StateTextRole).toString();
	painter->setFont(small);
	const qreal stateWidth = stateText.isEmpty() ? 0 : qMin(text.width() * 0.55, painter->fontMetrics().horizontalAdvance(stateText) + 12.0);
	if (!stateText.isEmpty()) {
		painter->setPen(state == Idle ? c.secondary : dot);
		painter->drawText(QRectF(text.right() - stateWidth, text.top(), stateWidth, text.height()), Qt::AlignRight | Qt::AlignVCenter,
			painter->fontMetrics().elidedText(stateText, Qt::ElideRight, int(stateWidth)));
	}

	const QRectF left = text.adjusted(0, 0, -stateWidth, 0);
	painter->setFont(nameFont);
	painter->setPen(c.text);
	painter->drawText(QRectF(left.left(), left.top(), left.width(), left.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(index.data(NameRole).toString(), Qt::ElideRight, int(left.width())));
	painter->setFont(small);
	painter->setPen(c.secondary);
	painter->drawText(QRectF(left.left(), left.center().y(), left.width(), left.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(index.data(DetailRole).toString(), Qt::ElideMiddle, int(left.width())));
	painter->restore();
}

void DeviceDelegate::paintTile(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const Theme::Colours &c = Theme::instance()->colours();
	const State state = State(index.data(StateRole).toInt());
	const QRectF card = QRectF(option.rect).adjusted(4, 4, -4, -4);
	const bool selected = option.state & QStyle::State_Selected;
	const bool hovered = (option.state & QStyle::State_MouseOver) && !option.widget->property("moving").toBool();

	painter->save();
	painter->setRenderHint(QPainter::Antialiasing);
	painter->setPen(QPen(selected ? c.accent : c.border, selected ? 1.5 : 1));
	painter->setBrush(hovered || selected ? c.raised : c.surface);
	painter->drawRoundedRect(card, 10, 10);

	QColor dot = c.faint;
	switch (state) {
	case Connecting: dot = c.warning; break;
	case Connected: dot = c.ok; break;
	case Failed: dot = c.danger; break;
	case Agent: dot = c.agent; break;
	default: break;
	}

	// On top the screen of an open device, or the mark of its kind.
	const QRectF frame(card.left() + 10, card.top() + 10, card.width() - 20, (card.width() - 20) * 9 / 16);
	QPainterPath round;
	round.addRoundedRect(frame, 6, 6);
	painter->setPen(Qt::NoPen);
	painter->setBrush(c.window);
	painter->drawPath(round);
	if (const QImage thumb = index.data(ThumbRole).value<QImage>(); !thumb.isNull()) {
		const QSizeF fitted = QSizeF(thumb.size()).scaled(frame.size(), Qt::KeepAspectRatio);
		painter->save();
		painter->setClipPath(round);
		painter->setRenderHint(QPainter::SmoothPixmapTransform);
		painter->drawImage(QRectF(frame.center().x() - fitted.width() / 2, frame.center().y() - fitted.height() / 2, fitted.width(), fitted.height()), thumb);
		painter->restore();
	} else {
		paintKind(painter, QRectF(frame.center().x() - 22, frame.center().y() - 22, 44, 44), index.data(TypeRole).toString(), c);
	}
	painter->setPen(QPen(c.border, 1));
	painter->setBrush(Qt::NoBrush);
	painter->drawPath(round);

	// Below: the state as a dot, the name, the address and kind, and the three dots of the menu.
	const QRectF menu = QRectF(menuRect(option.rect, true));
	painter->setPen(Qt::NoPen);
	painter->setBrush(hovered || selected ? c.secondary : c.faint);
	for (int step = -1; step <= 1; ++step)
		painter->drawEllipse(QPointF(menu.center().x(), menu.center().y() + step * 6.0), 1.7, 1.7);

	const QRectF text(frame.left() + 2, frame.bottom() + 8, menu.left() - frame.left() - 4, card.bottom() - frame.bottom() - 16);
	QFont nameFont = option.font;
	nameFont.setWeight(QFont::DemiBold);
	QFont small = option.font;
	small.setPointSizeF(option.font.pointSizeF() - 0.5);
	painter->setBrush(dot);
	painter->drawEllipse(QPointF(text.left() + 4, text.top() + text.height() / 4), 4, 4);
	painter->setFont(nameFont);
	painter->setPen(c.text);
	painter->drawText(QRectF(text.left() + 14, text.top(), text.width() - 14, text.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(index.data(NameRole).toString(), Qt::ElideRight, int(text.width() - 14)));
	const QString stateText = index.data(StateTextRole).toString();
	painter->setFont(small);
	painter->setPen(stateText.isEmpty() || state == Idle ? c.secondary : dot);
	painter->drawText(QRectF(text.left(), text.center().y(), text.width(), text.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(stateText.isEmpty() ? index.data(DetailRole).toString() : stateText, Qt::ElideRight, int(text.width())));
	painter->restore();
}

QSize DeviceDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const int state = index.data(StateRole).toInt();
	const bool hint = state == Hint, header = state == Header;
	if (option.widget && option.widget->property("grid").toBool()) {
		// A heading and a hint take a line of the grid for themselves.
		const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
		return (hint || header) && view ? QSize(view->viewport()->width() - 12, header ? 34 : 120) : tileSize();
	}
	return QSize(option.rect.width(), hint ? 120 : header ? 34 : 66);
}
