// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QRect>

#include <memory>
#include <vector>

namespace kvmux {

// The pictures of RFB's "Open H.264" encoding (50), which QEMU and wlroots' VNC servers can
// send: each rectangle of the screen that the server names is an H.264 stream of its own, and
// every update of it is the stream's next pictures. Decoded here, in software and at once, into
// the client's framebuffer: a rectangle can be any part of the screen, and the other encodings
// draw into the same picture.
class RfbH264 {
public:
	enum Flag : quint32 {
		ResetContext = 1,     // this rectangle's stream starts anew
		ResetAllContexts = 2, // every rectangle's does
	};

	RfbH264();
	~RfbH264();

	// One rectangle's data: Annex B, any number of whole pictures. Draws the last of them into
	// target, which is Format_RGB32. False: nothing was drawn (no key frame yet, or the data
	// does not decode); the connection goes on, the server sends a key frame in time.
	bool decode(const QRect &rect, quint32 flags, const QByteArray &data, QImage *target);
	void reset();
	// A picture was decoded since reset().
	bool used() const { return m_used; }

private:
	struct Stream;
	struct Slot {
		QRect rect;
		quint64 lastUsed = 0;
		std::unique_ptr<Stream> stream;
	};
	std::vector<Slot> m_slots;
	quint64 m_tick = 0;
	bool m_used = false;
};

// Splits Annex B data into its pictures (access units), each with the parameter sets that
// precede it. Most servers send one a rectangle; the encoding allows several.
QList<QByteArray> splitAnnexBPictures(const QByteArray &data);

} // namespace kvmux
