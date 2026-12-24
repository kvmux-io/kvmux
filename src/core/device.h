// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"
#include "core/videoframe.h"

#include <QImage>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QSize>

class QSslError;

namespace kvmux {

// One KVM device: the interface every driver implements.
//
// A driver overrides what its hardware can do and reports it in capabilities(); the defaults do
// nothing. All calls and signals are on the thread the device lives in. Nothing blocks.
//
// Keys are USB HID usage ids of the keyboard page (0x07): layout-independent, and what the
// target machine receives in the end. Each driver maps them to its own protocol.
class Device : public QObject {
	Q_OBJECT
public:
	enum class State { Disconnected, Connecting, Connected, Failed };
	Q_ENUM(State)

	explicit Device(const DeviceConfig &config, QObject *parent = nullptr);
	~Device() override;

	const DeviceConfig &config() const { return m_config; }
	State state() const { return m_state; }
	QString stateMessage() const { return m_stateMessage; }
	// With State::Failed: the device refused the user name or the password, so trying again
	// with the same ones is of no use. A front end asks for the password then.
	bool loginRefused() const { return m_loginRefused; }
	// Another password for the next open(), for this session only: typed by a person after
	// the saved one was missing or refused.
	void setPassword(const QString &password) { m_config.password = password; }

	virtual Capabilities capabilities() const = 0;
	virtual QList<PortInfo> ports() const;

	virtual void open() = 0;
	virtual void close() = 0;

	// Video, between startVideo() and stopVideo(). A device delivers it in one of two ways:
	// compressed, in videoPacket(), for a decoder (a KVM's H.264 stream); or as finished pictures,
	// in videoFrame() (a VNC framebuffer). VideoFeed takes either and gives pictures.
	virtual void startVideo();
	virtual void stopVideo();

	// Sound (Capability::Audio). Everyone who wants the machine's sound holds it with
	// retainAudio() until releaseAudio(); while somebody does, it comes in audioChunk(). A
	// device that has no sound now (nothing plays, nothing is plugged in) sends nothing.
	void retainAudio();
	void releaseAudio();
	bool audioWanted() const { return m_audioUsers > 0; }

	virtual void sendKey(quint16 hidUsage, bool down);
	virtual void sendMouseMoveAbsolute(double x, double y); // 0..1 of the picture, from top left
	virtual void sendMouseMoveRelative(int dx, int dy);
	// Capability::MouseRelative: makes the device a mouse that reports movement, not places,
	// or the usual one again. sendMouseMoveRelative() works only while it is one. A device
	// goes back to the usual mouse by itself when it closes.
	virtual void setMouseRelative(bool relative);
	// Capability::Resize: asks the machine for a screen of this size, in pixels, with its
	// contents drawn at this scale (100: one to one; 200: twice as large, for a dense display).
	// An empty size asks for the one the device is set up with. The device follows when and
	// as far as it can; the pictures tell what came of it.
	virtual void setScreenSize(const QSize &size, int scalePercent = 100);
	virtual void sendMouseButton(MouseButton button, bool down);
	virtual void sendMouseWheel(int dx, int dy);
	virtual void pasteText(const QString &text);
	virtual void selectPort(const QString &portId);

	// A text console (Capability::Terminal): what a person types goes in as bytes, as a
	// terminal sends them, and what the machine prints comes in terminalOutput(), escape
	// sequences and all. A Terminal turns the one into a screen and keys into the other.
	virtual void sendTerminalInput(const QByteArray &bytes);
	// How many characters the screen that shows it holds; the machine's programs lay their
	// output out for it.
	virtual void setTerminalSize(int columns, int rows);

	// Clipboard sharing (Capability::Clipboard). A front end tells the device what this
	// computer's clipboard holds; the machine gets it when something is pasted there. What is
	// copied on the machine comes in clipboardTextReceived(). The device's own settings say
	// which directions are open; a closed one does nothing.
	virtual void setClipboardText(const QString &text);
	// The same for a picture; it takes the text's place, and a text takes its place again.
	virtual void setClipboardImage(const QImage &image);
	// And for copied files and folders, by their paths on this computer.
	virtual void setClipboardFiles(const QStringList &paths);

	// Virtual media (Capability::VirtualMedia). Every call returns at once; mediaChanged() tells
	// each new state, and mediaFailed() what the device refused. While a change is on its way,
	// mediaState().working is set.
	// Stream settings (Capability::StreamSettings): what the device told of them, empty until
	// it did. streamSettingsChanged() follows each change, also one made elsewhere.
	virtual QList<StreamSetting> streamSettings() const;
	virtual void setStreamSetting(const QString &id, int value);

	virtual MediaState mediaState() const;
	virtual void refreshMedia();
	// Shows an image from the device's store to the machine (mediaState().canInsert): an .iso
	// as a CD, any other image as a flash drive that cannot be written to.
	virtual void insertMedia(const QString &image);
	// Shows the whole store to the machine as a flash drive (mediaState().canShare).
	virtual void shareMediaStore();
	virtual void ejectMedia(); // takes away what the machine sees; the image stays chosen
	virtual void uploadMedia(const QString &localFile); // into the store, under the file's name
	virtual void cancelMediaUpload();
	virtual void removeMedia(const QString &image); // deletes it from the store

	// Presses the keys in order, then releases them in reverse: a combination such as
	// Ctrl+Alt+Delete, or a single key. Returns at once; the events go out over the next moments.
	void tapKeys(const QList<quint16> &hidUsages);

	// Accept this certificate from now on (see certificateRejected). Call open() again after.
	virtual void trustCertificate(const QByteArray &sha256);

signals:
	void stateChanged(kvmux::Device::State state, const QString &message);
	void videoPacket(const kvmux::VideoPacket &packet);
	void videoFrame(const kvmux::VideoFrame &frame);
	void videoReset(); // the stream starts anew (a new resolution, a new source)
	void audioChunk(const kvmux::AudioChunk &chunk);
	void terminalOutput(const QByteArray &bytes);
	void portsChanged();
	void clipboardTextReceived(const QString &text);
	void clipboardImageReceived(const QImage &image);
	// Files and folders copied on the machine, fetched to these paths on this computer.
	void clipboardFilesReceived(const QStringList &paths);
	// Something a person should know about the shared clipboard: a copy too large to fetch.
	void clipboardNotice(const QString &message);
	void streamSettingsChanged();
	void mediaChanged();
	void mediaFailed(const QString &message);
	// From a device whose picture has no mouse pointer in it (a remote desktop, which sends the
	// pointer apart): the pointer's shape there, for a front end to show as its own pointer over
	// the picture. A null image is the usual arrow; a transparent one, no pointer at all.
	void pointerShapeChanged(const QImage &shape, const QPoint &hotSpot);
	// The device showed a certificate that does not verify and is not the trusted one. The
	// connection fails after this. details is text for a person: who, until when, fingerprint.
	void certificateRejected(const QByteArray &sha256, const QString &details);

protected:
	void setState(State state, const QString &message = {});
	// For a driver, before the setState(State::Failed) of a refused login.
	void markLoginRefused() { m_loginRefused = true; }
	// The first holder of the sound came, or the last one left. For a driver that has
	// something to open or close for it; audioWanted() tells the rest.
	virtual void audioWantedChanged(bool wanted);

	// For a driver's sslErrors handlers. True: the errors are only about the certificate this
	// device is trusted with, so ignore them. False: the connection must fail; the first time
	// since clearCertificateRejection(), certificateRejected() is sent.
	bool acceptTlsErrors(const QList<QSslError> &errors);
	bool certificateWasRejected() const { return m_certificateRejected; }
	void clearCertificateRejection() { m_certificateRejected = false; } // at the start of open()

private:
	DeviceConfig m_config;
	State m_state = State::Disconnected;
	QString m_stateMessage;
	bool m_certificateRejected = false;
	bool m_loginRefused = false;
	int m_audioUsers = 0;
};

} // namespace kvmux
