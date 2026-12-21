// SPDX-License-Identifier: Apache-2.0
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "core/drivers/rdp/rdpdevice.h"

#include "core/audio.h"
#include "core/keymap.h"
#include "core/tlstrust.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimeZone>
#include <QBuffer>
#include <QImage>
#include <QtEndian>
#include <QLocale>
#include <QLoggingCategory>
#include <QSslCertificate>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <freerdp/client.h>
#include <freerdp/addin.h>
#include <freerdp/channels/rdpsnd.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/channels/disp.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client/disp.h>
#include <freerdp/client/rdpsnd.h>
#include <freerdp/freerdp.h>
#include <freerdp/codec/audio.h>
#include <freerdp/codec/color.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/graphics.h>
#include <freerdp/input.h>
#include <freerdp/scancode.h>
#include <winpr/synch.h>
#include <winpr/winsock.h>
#include <winpr/wlog.h>

Q_LOGGING_CATEGORY(lcRdp, "kvmux.rdp")
Q_LOGGING_CATEGORY(lcRdpSound, "kvmux.rdp.sound")

namespace kvmux {

namespace {

// The clipboard format for text: UTF-16, ended by a zero (Windows' CF_UNICODETEXT).
constexpr UINT32 kUnicodeText = 13;
// And for a picture: a bitmap header and its pixels, without a file header (CF_DIB).
constexpr UINT32 kDib = 8;
// Larger pictures stay where they are: 8K at 32 bits is 127 MB.
constexpr qsizetype kMaxDib = 140 * 1000 * 1000;

// A picture as CF_DIB: 32 bits a pixel, uncompressed, bottom row first.
QByteArray dibFromImage(const QImage &source)
{
	const QImage image = source.convertToFormat(QImage::Format_RGB32);
	if (image.isNull() || qsizetype(image.width()) * image.height() * 4 + 40 > kMaxDib)
		return {};
	QByteArray dib(40 + qsizetype(image.width()) * image.height() * 4, 0);
	uchar *header = reinterpret_cast<uchar *>(dib.data());
	qToLittleEndian<quint32>(40, header);
	qToLittleEndian<qint32>(image.width(), header + 4);
	qToLittleEndian<qint32>(image.height(), header + 8);
	qToLittleEndian<quint16>(1, header + 12);  // planes
	qToLittleEndian<quint16>(32, header + 14); // bits a pixel
	qToLittleEndian<quint32>(quint32(dib.size() - 40), header + 20);
	const qsizetype stride = qsizetype(image.width()) * 4;
	for (int y = 0; y < image.height(); ++y) {
		const QRgb *from = reinterpret_cast<const QRgb *>(image.constScanLine(image.height() - 1 - y));
		uchar *to = header + 40 + y * stride;
		for (int x = 0; x < image.width(); ++x)
			qToLittleEndian<quint32>(from[x], to + x * 4); // blue, green, red, unused
	}
	return dib;
}

// CF_DIB as a picture: with the file header a .bmp has in front, Qt reads every kind of it.
QImage imageFromDib(const QByteArray &dib)
{
	if (dib.size() < 40)
		return {};
	const uchar *header = reinterpret_cast<const uchar *>(dib.constData());
	const quint32 headerSize = qFromLittleEndian<quint32>(header);
	const quint16 bits = qFromLittleEndian<quint16>(header + 14);
	const quint32 compression = qFromLittleEndian<quint32>(header + 16);
	quint32 colours = qFromLittleEndian<quint32>(header + 32);
	if (colours == 0 && bits <= 8)
		colours = 1u << bits;
	// A 40-byte header with "bit fields" is followed by three colour masks.
	const quint32 pixels = headerSize + (headerSize == 40 && compression == 3 ? 12 : 0) + colours * 4;
	if (pixels >= quint32(dib.size()))
		return {};
	QByteArray file(14, 0);
	file[0] = 'B';
	file[1] = 'M';
	qToLittleEndian<quint32>(quint32(14 + dib.size()), reinterpret_cast<uchar *>(file.data()) + 2);
	qToLittleEndian<quint32>(14 + pixels, reinterpret_cast<uchar *>(file.data()) + 10);
	file += dib;
	QImage image;
	image.loadFromData(file, "BMP");
	// Windows leaves the fourth byte of 32-bit pixels at zero, which would read as transparent.
	return image.hasAlphaChannel() ? image.convertToFormat(QImage::Format_RGB32) : image;
}

// Files cross as a list of what there is (Windows' "FileGroupDescriptorW" format), and then
// piece by piece, as the pasting side asks for them. The format has no fixed number: each side
// tells its own with the name.
const char kFileListName[] = "FileGroupDescriptorW";
constexpr UINT32 kFileList = 0xC0F0;     // this side's number for it
constexpr qsizetype kDescriptorSize = 592; // one entry of the list (FILEDESCRIPTORW)
constexpr UINT32 kFilePiece = 512 * 1024;  // asked for at a time
constexpr UINT32 kLargestPiece = 16 * 1024 * 1024;
constexpr int kMostFiles = 20000;
constexpr qint64 kFileTimeEpoch = 11644473600000; // milliseconds from 1601 to 1970

struct ClipFile {
	QString path;       // on this computer
	QString name;       // in the list: below the copied folder, parts joined by backslashes
	bool folder = false;
	qint64 size = -1;   // unknown when the list did not say
	QDateTime modified;
};

// What a copy of these files and folders holds: each of them, and everything in the folders.
QList<ClipFile> filesBelow(const QStringList &paths)
{
	QList<ClipFile> files;
	const auto add = [&files](const QFileInfo &info, const QString &name) {
		if (name.size() < 260 && files.size() < kMostFiles)
			files.append({info.absoluteFilePath(), name, info.isDir(), info.isDir() ? 0 : info.size(), info.lastModified()});
	};
	for (const QString &path : paths) {
		const QFileInfo top(path);
		if (!top.exists())
			continue;
		add(top, top.fileName());
		if (!top.isDir())
			continue;
		QList<ClipFile> inside;
		const QDir folder(top.absoluteFilePath());
		QDirIterator each(folder.path(), QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
		while (each.hasNext()) {
			const QFileInfo info = each.nextFileInfo();
			const QString name = top.fileName() + QLatin1Char('\\') + folder.relativeFilePath(info.absoluteFilePath()).replace(QLatin1Char('/'), QLatin1Char('\\'));
			if (name.size() < 260)
				inside.append({info.absoluteFilePath(), name, info.isDir(), info.isDir() ? 0 : info.size(), info.lastModified()});
		}
		// A folder before what is in it.
		std::sort(inside.begin(), inside.end(), [](const ClipFile &a, const ClipFile &b) { return a.name < b.name; });
		for (const ClipFile &file : std::as_const(inside)) {
			if (files.size() < kMostFiles)
				files.append(file);
		}
	}
	return files;
}

QByteArray fileListFrom(const QList<ClipFile> &files)
{
	QByteArray list(4 + files.size() * kDescriptorSize, 0);
	uchar *at = reinterpret_cast<uchar *>(list.data());
	qToLittleEndian<quint32>(quint32(files.size()), at);
	at += 4;
	for (const ClipFile &file : files) {
		qToLittleEndian<quint32>(0x4 | 0x20 | 0x40 | 0x4000, at); // attributes, time written, size; show progress
		qToLittleEndian<quint32>(file.folder ? 0x10 : 0x80, at + 36);
		qToLittleEndian<quint64>(quint64(file.modified.toMSecsSinceEpoch() + kFileTimeEpoch) * 10000, at + 56);
		qToLittleEndian<quint32>(quint32(quint64(file.size) >> 32), at + 64);
		qToLittleEndian<quint32>(quint32(quint64(file.size) & 0xffffffff), at + 68);
		for (qsizetype i = 0; i < file.name.size(); ++i)
			qToLittleEndian<quint16>(file.name[i].unicode(), at + 72 + i * 2);
		at += kDescriptorSize;
	}
	return list;
}

// The other side's list. Its names come from another machine: one that would leave the folder
// it is fetched into ends the list, and so nothing is fetched.
QList<ClipFile> filesFromList(const QByteArray &list, bool *ok)
{
	QList<ClipFile> files;
	*ok = false;
	if (list.size() < 4)
		return files;
	const uchar *at = reinterpret_cast<const uchar *>(list.constData());
	const quint32 count = qFromLittleEndian<quint32>(at);
	if (count > quint32(kMostFiles) || qsizetype(4 + count * kDescriptorSize) > list.size())
		return files;
	at += 4;
	for (quint32 i = 0; i < count; ++i, at += kDescriptorSize) {
		ClipFile file;
		const quint32 flags = qFromLittleEndian<quint32>(at);
		file.folder = (flags & 0x4) && (qFromLittleEndian<quint32>(at + 36) & 0x10);
		if (flags & 0x20)
			file.modified = QDateTime::fromMSecsSinceEpoch(qint64(qFromLittleEndian<quint64>(at + 56) / 10000) - kFileTimeEpoch, QTimeZone::UTC);
		if (file.folder)
			file.size = 0;
		else if (flags & 0x40)
			file.size = qint64((quint64(qFromLittleEndian<quint32>(at + 64)) << 32) | qFromLittleEndian<quint32>(at + 68));
		file.name = QString::fromUtf16(reinterpret_cast<const char16_t *>(at + 72), 260);
		if (const qsizetype end = file.name.indexOf(QChar(u'\0')); end >= 0)
			file.name.truncate(end);
		const QStringList parts = file.name.split(QLatin1Char('\\'));
		for (const QString &part : parts) {
			if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..") || part.contains(QLatin1Char('/'))
				|| part.contains(QLatin1Char(':')))
				return {};
		}
		files.append(file);
	}
	*ok = true;
	return files;
}

// At most this often a picture goes to the device's thread, in milliseconds.
constexpr int kFrameInterval = 15;
// A screen size the server did not follow is asked for again after this long, this often.
constexpr int kSizeWait = 1500;
constexpr int kSizeTries = 4;

struct RdpContext {
	rdpClientContext common; // must be first: FreeRDP allocates and uses it
	RdpLink *link;
};

// FreeRDP writes its log to the standard output, which belongs to the program (the MCP bridge
// speaks its protocol there): move it to the error output. And it reports there what this driver
// reports itself, as errors, so it is off unless WLOG_LEVEL asks for it.
void quietFreeRdpLog()
{
	static std::once_flag once;
	std::call_once(once, [] {
		wLog *root = WLog_GetRoot();
		if (!root)
			return;
		if (qEnvironmentVariableIsEmpty("WLOG_LEVEL"))
			WLog_SetLogLevel(root, WLOG_OFF);
		static char stream[] = "stderr";
		if (wLogAppender *appender = WLog_GetLogAppender(root))
			WLog_ConfigureAppender(appender, "outputstream", stream);
	});
}

} // namespace

// What the device and its FreeRDP thread share. The thread keeps it alive until it has ended,
// which can be after the device closed or is gone.
struct RdpLink : std::enable_shared_from_this<RdpLink> {
	struct Input {
		enum Kind { Key, Unicode, Move, Button, ExtendedButton } kind;
		quint16 flags = 0;
		quint16 code = 0;
		bool down = false, extended = false;
		double x = 0, y = 0;
	};

	RdpLink() : wake(CreateEvent(nullptr, TRUE, FALSE, nullptr)), done(CreateEvent(nullptr, TRUE, FALSE, nullptr)) {}
	~RdpLink()
	{
		CloseHandle(wake);
		CloseHandle(done);
	}

	DeviceConfig config;
	HANDLE wake, done;
	std::mutex mutex;              // for the three below
	RdpDevice *device = nullptr;   // null once the device closed; written on the device's thread
	std::deque<Input> inputs;
	rdpContext *live = nullptr;    // the thread's context, while it has one
	std::atomic<bool> stop{false};
	std::atomic<bool> videoWanted{false};
	std::atomic<bool> framePending{false}; // a picture is on its way to the device's thread
	std::atomic<bool> refresh{false};      // the device wants the picture as it is now
	std::atomic<bool> audioWanted{false};  // somebody listens: the sound goes on to the device
	QSize screenSize;                      // under the mutex: the size asked for; empty: as set up
	int screenScale = 100;                 // the same
	std::atomic<bool> screenSizeChanged{false};
	QString clipboardText;                 // this computer's, under the mutex
	QByteArray clipboardImage;             // the same, a picture as CF_DIB
	QStringList clipboardPaths;            // the same, files and folders; one of the three at most
	std::atomic<bool> clipboardChanged{false};

	// The thread's own.
	bool certificateRefused = false;
	// The channels run on this link's thread too (see configure()). What the device's thread
	// also reads stays atomic.
	std::atomic<bool> painted{false}; // the server drew something: before that, the buffer is empty
	std::atomic<bool> dirty{false};
	QElapsedTimer sinceFrame;
	quint16 mouseX = 0, mouseY = 0;
	bool sound = true;                                     // from the device's settings: the sound comes here
	bool clipboardSends = true, clipboardReceives = false; // the same
	bool clipboardImages = false;                          // pictures too, not only text
	bool clipboardFiles = false;                           // and files
	qint64 fetchLimit = 0;                                 // the largest copy to fetch, in bytes; 0: any
	UINT32 clipboardAsked = 0;                             // the format of the request under way
	UINT32 serverClipboardFlags = 0;                       // what the server's clipboard can do
	UINT32 serverFileList = 0;                             // the server's number for a list of files

	// Files this computer copied, as the server was told them; it asks for pieces by position.
	QList<ClipFile> sent;
	QFile sentFile;
	int sentOpen = -1;
	// Files the server copied, on their way into fetchFolder; -1: nothing is being fetched.
	QList<ClipFile> fetched;
	int fetchIndex = -1;
	qint64 fetchOffset = 0;
	QFile fetchFile;
	QString fetchFolder;
	UINT32 fetchStream = 0;
	int fetchCount = 0; // makes each copy's folder
	CliprdrClientContext *clipboard = nullptr;             // once the server is ready for it
	std::atomic<DispClientContext *> display{nullptr};     // once the server said it takes new sizes
	int sentScale = 100;
	// A size that was asked for and has not come yet. A server that is still signing the
	// user in takes the request and does nothing, so it is asked again, a few times.
	bool sizeAwaited = false;
	int sizeTries = 0;
	QElapsedTimer sinceSizeSent;
	QSize configuredSize;                                  // the device's own setting
	void sendScreenSize();

	static RdpLink *of(rdpContext *context) { return reinterpret_cast<RdpContext *>(context)->link; }

	// Runs f(device) on the device's thread, unless the device closed meanwhile.
	template <typename F> void post(F f)
	{
		std::lock_guard lock(mutex);
		if (!device)
			return;
		QMetaObject::invokeMethod(device, [self = shared_from_this(), f = std::move(f)] {
			if (self->device)
				f(self->device);
		}, Qt::QueuedConnection);
	}

	void push(const Input &input)
	{
		{
			std::lock_guard lock(mutex);
			inputs.push_back(input);
		}
		SetEvent(wake);
	}

	void fail(const QString &message, bool loginRefused = false)
	{
		post([message, loginRefused](RdpDevice *device) {
			qCWarning(lcRdp).noquote() << device->config().name << message;
			device->drop();
			if (loginRefused)
				device->markLoginRefused();
			device->setState(Device::State::Failed, message);
		});
	}

	void run();
	bool configure(rdpSettings *settings);
	QString connectError(rdpContext *context) const;
	void applyInputs(rdpContext *context);
	void sendFrame(rdpContext *context);
	void offerClipboard();
	bool filesCross() const { return clipboardFiles && (serverClipboardFlags & CB_STREAM_FILECLIP_ENABLED); }
	QString clipboardFolder() const;
	void serveFilePiece(const CLIPRDR_FILE_CONTENTS_REQUEST *request);
	void startFetch(const QByteArray &list);
	UINT fetchOn();
	void endFetch(bool complete);
	void say(const QString &message) { post([message](RdpDevice *device) { emit device->clipboardNotice(message); }); }

	static void channelConnected(void *context, const ChannelConnectedEventArgs *e);
	static void channelDisconnected(void *context, const ChannelDisconnectedEventArgs *e);

	static BOOL clientNew(freerdp *instance, rdpContext *context);
	static BOOL preConnect(freerdp *instance);
	static BOOL postConnect(freerdp *instance);
	static void postDisconnect(freerdp *instance);
	static BOOL beginPaint(rdpContext *context);
	static BOOL endPaint(rdpContext *context);
	static BOOL desktopResize(rdpContext *context);
	static DWORD verifyCertificate(freerdp *instance, const char *host, UINT16 port, const char *commonName,
		const char *subject, const char *issuer, const char *fingerprint, DWORD flags);
	static DWORD verifyChangedCertificate(freerdp *instance, const char *host, UINT16 port, const char *commonName,
		const char *subject, const char *issuer, const char *fingerprint, const char *oldSubject,
		const char *oldIssuer, const char *oldFingerprint, DWORD flags);
};

// The sound channel. FreeRDP's own channel speaks with the server and unpacks what is
// compressed; what it then has to play goes to a "device" it loads by name. This is one, named
// kvmux, which plays nothing itself: it hands the sound on to the device's thread.
namespace {

constexpr char kSoundSystem[] = "kvmux";

struct RdpSound {
	rdpsndDevicePlugin plugin = {}; // must be first: FreeRDP knows only this part
	RdpLink *link = nullptr;
	AudioResampler resampler;
	int channels = 2;
	std::vector<qint16> samples;
};

BOOL soundFormatSupported(rdpsndDevicePlugin *, const AUDIO_FORMAT *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM && format->wBitsPerSample == 16
		&& (format->nChannels == 1 || format->nChannels == 2) && format->nSamplesPerSec >= 8000;
}

BOOL soundOpen(rdpsndDevicePlugin *plugin, const AUDIO_FORMAT *format, UINT32)
{
	if (!soundFormatSupported(plugin, format))
		return FALSE;
	auto *sound = reinterpret_cast<RdpSound *>(plugin);
	sound->channels = format->nChannels;
	sound->resampler.reset(int(format->nSamplesPerSec), format->nChannels);
	qCDebug(lcRdp) << "sound opens:" << format->nSamplesPerSec << "Hz," << format->nChannels << "channels";
	return TRUE;
}

UINT soundPlay(rdpsndDevicePlugin *plugin, const BYTE *data, size_t size)
{
	auto *sound = reinterpret_cast<RdpSound *>(plugin);
	if (!sound->link->audioWanted)
		return 0;
	const size_t frames = size / (2 * size_t(sound->channels));
	qCDebug(lcRdpSound) << "sound:" << frames << "frames";
	sound->samples.resize(frames * size_t(sound->channels));
	memcpy(sound->samples.data(), data, sound->samples.size() * 2); // the server's bytes may lie anywhere
	const AudioChunk chunk = sound->resampler.convert(sound->samples.data(), qsizetype(frames));
	sound->link->post([chunk](RdpDevice *device) {
		if (device->audioWanted())
			emit device->audioChunk(chunk);
	});
	return 0; // how long until it is heard, in ms, as far as this side knows
}

UINT VCAPITYPE soundEntry(PFREERDP_RDPSND_DEVICE_ENTRY_POINTS points)
{
	rdpContext *context = freerdp_rdpsnd_get_context(points->rdpsnd);
	if (!context)
		return ERROR_INTERNAL_ERROR;
	auto *sound = new RdpSound;
	sound->link = RdpLink::of(context);
	sound->plugin.FormatSupported = soundFormatSupported;
	sound->plugin.Open = soundOpen;
	sound->plugin.GetVolume = [](rdpsndDevicePlugin *) -> UINT32 { return 0xFFFFFFFF; };
	sound->plugin.SetVolume = [](rdpsndDevicePlugin *, UINT32) -> BOOL { return TRUE; };
	sound->plugin.Play = soundPlay;
	sound->plugin.Close = [](rdpsndDevicePlugin *) {};
	sound->plugin.Free = [](rdpsndDevicePlugin *plugin) { delete reinterpret_cast<RdpSound *>(plugin); };
	points->pRegisterRdpsndDevice(points->rdpsnd, &sound->plugin);
	return CHANNEL_RC_OK;
}

// FreeRDP asks one function for every part it loads by name. This one answers for the sound
// device above and leaves the rest to FreeRDP's own.
PVIRTUALCHANNELENTRY loadAddin(LPCSTR name, LPCSTR subsystem, LPCSTR type, DWORD flags)
{
	if (name && subsystem && strcmp(name, RDPSND_CHANNEL_NAME) == 0 && strcmp(subsystem, kSoundSystem) == 0)
		return reinterpret_cast<PVIRTUALCHANNELENTRY>(soundEntry);
	return freerdp_channels_load_static_addin_entry(name, subsystem, type, flags);
}

} // namespace

BOOL RdpLink::clientNew(freerdp *instance, rdpContext *)
{
	instance->PreConnect = preConnect;
	instance->PostConnect = postConnect;
	instance->PostDisconnect = postDisconnect;
	instance->VerifyCertificateEx = verifyCertificate;
	instance->VerifyChangedCertificateEx = verifyChangedCertificate;
	instance->LoadChannels = freerdp_client_load_channels;
	return TRUE;
}

BOOL RdpLink::preConnect(freerdp *instance)
{
	// FreeRDP's own handlers set up the channels it knows, among them the graphics pipeline,
	// which draws into the same buffer.
	PubSub_SubscribeChannelConnected(instance->context->pubSub, channelConnected);
	PubSub_SubscribeChannelDisconnected(instance->context->pubSub, channelDisconnected);
	return TRUE;
}

BOOL RdpLink::postConnect(freerdp *instance)
{
	if (!gdi_init(instance, PIXEL_FORMAT_BGRX32))
		return FALSE;
	rdpUpdate *update = instance->context->update;
	update->BeginPaint = beginPaint;
	update->EndPaint = endPaint;
	update->DesktopResize = desktopResize;

	// The mouse pointer is not in the picture: the server sends its shape, which goes on to the
	// front end. Nothing is kept per pointer here; a shape is decoded each time it is set.
	rdpPointer pointer = {};
	pointer.size = sizeof(rdpPointer);
	pointer.New = [](rdpContext *, rdpPointer *) -> BOOL { return TRUE; };
	pointer.Free = [](rdpContext *, rdpPointer *) {};
	pointer.Set = [](rdpContext *context, rdpPointer *shown) -> BOOL {
		QImage shape(int(shown->width), int(shown->height), QImage::Format_ARGB32);
		if (shape.isNull()
			|| !freerdp_image_copy_from_pointer_data(shape.bits(), PIXEL_FORMAT_BGRA32, UINT32(shape.bytesPerLine()), 0, 0,
				shown->width, shown->height, shown->xorMaskData, shown->lengthXorMask, shown->andMaskData,
				shown->lengthAndMask, shown->xorBpp, &context->gdi->palette))
			return FALSE;
		of(context)->post([shape, hotSpot = QPoint(int(shown->xPos), int(shown->yPos))](RdpDevice *device) {
			emit device->pointerShapeChanged(shape, hotSpot);
		});
		return TRUE;
	};
	pointer.SetNull = [](rdpContext *context) -> BOOL {
		QImage none(1, 1, QImage::Format_ARGB32);
		none.fill(Qt::transparent);
		of(context)->post([none](RdpDevice *device) { emit device->pointerShapeChanged(none, QPoint()); });
		return TRUE;
	};
	pointer.SetDefault = [](rdpContext *context) -> BOOL {
		of(context)->post([](RdpDevice *device) { emit device->pointerShapeChanged(QImage(), QPoint()); });
		return TRUE;
	};
	pointer.SetPosition = [](rdpContext *, UINT32, UINT32) -> BOOL { return TRUE; };
	graphics_register_pointer(instance->context->graphics, &pointer);
	of(instance->context)->post([](RdpDevice *device) { device->setState(Device::State::Connected); });
	return TRUE;
}

void RdpLink::postDisconnect(freerdp *instance)
{
	PubSub_UnsubscribeChannelConnected(instance->context->pubSub, channelConnected);
	PubSub_UnsubscribeChannelDisconnected(instance->context->pubSub, channelDisconnected);
	gdi_free(instance);
}

// The clipboard channel. Text, and pictures when the device's settings allow them: each side
// tells the other when it has something new (a format list), and the thing itself crosses when
// the other side asks for it. Windows asks when
// something is pasted; this side asks at once, so that this computer's clipboard has the text.
void RdpLink::channelConnected(void *context, const ChannelConnectedEventArgs *e)
{
	if (strcmp(e->name, DISP_DVC_CHANNEL_NAME) == 0) {
		// The channel for a new screen size. It can be used once the server has told its limits.
		auto *display = static_cast<DispClientContext *>(e->pInterface);
		display->custom = of(static_cast<rdpContext *>(context));
		display->DisplayControlCaps = [](DispClientContext *display, UINT32, UINT32, UINT32) -> UINT {
			auto *link = static_cast<RdpLink *>(display->custom);
			link->display = display;
			link->sendScreenSize(); // a size asked for before the channel was there
			return CHANNEL_RC_OK;
		};
		return;
	}
	if (strcmp(e->name, CLIPRDR_SVC_CHANNEL_NAME) != 0) {
		freerdp_client_OnChannelConnectedEventHandler(context, e);
		return;
	}
	auto *clip = static_cast<CliprdrClientContext *>(e->pInterface);
	clip->custom = of(static_cast<rdpContext *>(context));
	clip->ServerCapabilities = [](CliprdrClientContext *clip, const CLIPRDR_CAPABILITIES *capabilities) -> UINT {
		if (capabilities->cCapabilitiesSets > 0 && capabilities->capabilitySets->capabilitySetType == CB_CAPSTYPE_GENERAL)
			static_cast<RdpLink *>(clip->custom)->serverClipboardFlags
				= reinterpret_cast<const CLIPRDR_GENERAL_CAPABILITY_SET *>(capabilities->capabilitySets)->generalFlags;
		return CHANNEL_RC_OK;
	};
	clip->MonitorReady = [](CliprdrClientContext *clip, const CLIPRDR_MONITOR_READY *) -> UINT {
		auto *link = static_cast<RdpLink *>(clip->custom);
		CLIPRDR_GENERAL_CAPABILITY_SET general = {};
		general.capabilitySetType = CB_CAPSTYPE_GENERAL;
		general.capabilitySetLength = 12;
		general.version = CB_CAPS_VERSION_2;
		general.generalFlags = CB_USE_LONG_FORMAT_NAMES;
		if (link->clipboardFiles)
			general.generalFlags |= CB_STREAM_FILECLIP_ENABLED | CB_FILECLIP_NO_FILE_PATHS | CB_HUGE_FILE_SUPPORT_ENABLED;
		CLIPRDR_CAPABILITIES capabilities = {};
		capabilities.cCapabilitiesSets = 1;
		capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET *>(&general);
		if (const UINT error = clip->ClientCapabilities(clip, &capabilities))
			return error;
		link->clipboard = clip;
		link->offerClipboard();
		return CHANNEL_RC_OK;
	};
	clip->ServerFormatList = [](CliprdrClientContext *clip, const CLIPRDR_FORMAT_LIST *list) -> UINT {
		auto *link = static_cast<RdpLink *>(clip->custom);
		CLIPRDR_FORMAT_LIST_RESPONSE answer = {};
		answer.common.msgType = CB_FORMAT_LIST_RESPONSE;
		answer.common.msgFlags = CB_RESPONSE_OK;
		if (const UINT error = clip->ClientFormatListResponse(clip, &answer))
			return error;
		// The server's clipboard changed: files still on their way from it are no longer there.
		link->endFetch(false);
		if (!link->clipboardReceives)
			return CHANNEL_RC_OK;
		// Files when there are files. Else text when there is text (a program that copies text
		// and a picture means the text); else a picture.
		bool text = false, picture = false;
		link->serverFileList = 0;
		for (UINT32 i = 0; i < list->numFormats; ++i) {
			text = text || list->formats[i].formatId == kUnicodeText;
			picture = picture || list->formats[i].formatId == kDib;
			if (list->formats[i].formatName && strcmp(list->formats[i].formatName, kFileListName) == 0)
				link->serverFileList = list->formats[i].formatId;
		}
		const bool files = link->serverFileList && link->filesCross();
		if (!files && !text && !(picture && link->clipboardImages))
			return CHANNEL_RC_OK;
		CLIPRDR_FORMAT_DATA_REQUEST request = {};
		request.common.msgType = CB_FORMAT_DATA_REQUEST;
		request.common.dataLen = 4;
		request.requestedFormatId = link->clipboardAsked = files ? link->serverFileList : text ? kUnicodeText : kDib;
		return clip->ClientFormatDataRequest(clip, &request);
	};
	clip->ServerFormatListResponse = [](CliprdrClientContext *, const CLIPRDR_FORMAT_LIST_RESPONSE *) -> UINT { return CHANNEL_RC_OK; };
	clip->ServerFormatDataResponse = [](CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_RESPONSE *response) -> UINT {
		auto *link = static_cast<RdpLink *>(clip->custom);
		if (!link->clipboardReceives || response->common.msgFlags != CB_RESPONSE_OK || !response->requestedFormatData)
			return CHANNEL_RC_OK;
		if (link->serverFileList && link->clipboardAsked == link->serverFileList) {
			link->startFetch(QByteArray(reinterpret_cast<const char *>(response->requestedFormatData), qsizetype(response->common.dataLen)));
			return CHANNEL_RC_OK;
		}
		if (link->clipboardAsked == kDib) {
			const QImage image = imageFromDib(QByteArray(reinterpret_cast<const char *>(response->requestedFormatData), qsizetype(response->common.dataLen)));
			if (!image.isNull())
				link->post([image](RdpDevice *device) { emit device->clipboardImageReceived(image); });
			return CHANNEL_RC_OK;
		}
		QString text = QString::fromUtf16(reinterpret_cast<const char16_t *>(response->requestedFormatData), qsizetype(response->common.dataLen / 2));
		if (const qsizetype end = text.indexOf(QChar(u'\0')); end >= 0)
			text.truncate(end);
		text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
		link->post([text](RdpDevice *device) { emit device->clipboardTextReceived(text); });
		return CHANNEL_RC_OK;
	};
	clip->ServerFormatDataRequest = [](CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_REQUEST *request) -> UINT {
		auto *link = static_cast<RdpLink *>(clip->custom);
		QString text;
		QByteArray image;
		QStringList paths;
		if (link->clipboardSends) {
			std::lock_guard lock(link->mutex);
			if (request->requestedFormatId == kUnicodeText)
				text = link->clipboardText;
			else if (request->requestedFormatId == kDib && link->clipboardImages)
				image = link->clipboardImage;
			else if (request->requestedFormatId == kFileList && link->filesCross())
				paths = link->clipboardPaths;
		}
		CLIPRDR_FORMAT_DATA_RESPONSE answer = {};
		answer.common.msgType = CB_FORMAT_DATA_RESPONSE;
		if (!paths.isEmpty()) {
			// The list as the files are now; the pieces the server asks for next are from it.
			link->sentFile.close();
			link->sentOpen = -1;
			link->sent = filesBelow(paths);
			image = fileListFrom(link->sent);
		}
		if (!image.isEmpty()) {
			answer.common.msgFlags = CB_RESPONSE_OK;
			answer.common.dataLen = UINT32(image.size());
			answer.requestedFormatData = reinterpret_cast<const BYTE *>(image.constData());
			return clip->ClientFormatDataResponse(clip, &answer);
		}
		if (text.isEmpty()) {
			answer.common.msgFlags = CB_RESPONSE_FAIL;
			return clip->ClientFormatDataResponse(clip, &answer);
		}
		// Windows' line ends, and the zero at the end.
		text.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(QLatin1String("\n"), QLatin1String("\r\n"));
		answer.common.msgFlags = CB_RESPONSE_OK;
		answer.common.dataLen = UINT32((text.size() + 1) * 2);
		answer.requestedFormatData = reinterpret_cast<const BYTE *>(text.utf16());
		return clip->ClientFormatDataResponse(clip, &answer);
	};
	clip->ServerFileContentsRequest = [](CliprdrClientContext *clip, const CLIPRDR_FILE_CONTENTS_REQUEST *request) -> UINT {
		static_cast<RdpLink *>(clip->custom)->serveFilePiece(request);
		return CHANNEL_RC_OK;
	};
	clip->ServerFileContentsResponse = [](CliprdrClientContext *clip, const CLIPRDR_FILE_CONTENTS_RESPONSE *response) -> UINT {
		auto *link = static_cast<RdpLink *>(clip->custom);
		if (link->fetchIndex < 0 || response->streamId != link->fetchStream)
			return CHANNEL_RC_OK; // the answer to a copy given up meanwhile
		ClipFile &file = link->fetched[link->fetchIndex];
		const qint64 size = response->cbRequested;
		const bool usable = response->common.msgFlags == CB_RESPONSE_OK && (size == 0 || response->requestedData)
			&& (size > 0 || file.size < 0);
		if (!usable || link->fetchFile.write(reinterpret_cast<const char *>(response->requestedData), size) != size) {
			link->endFetch(false);
			link->say(RdpDevice::tr("The copied files could not be fetched from the remote desktop"));
			return CHANNEL_RC_OK;
		}
		link->fetchOffset += size;
		if (file.size < 0 && size < qint64(kFilePiece))
			file.size = link->fetchOffset; // a short piece is the last one
		return link->fetchOn();
	};
}

// Where the files the server copied are kept: one folder for each device, emptied when a
// connection starts, with one folder inside for each copy.
QString RdpLink::clipboardFolder() const
{
	return QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/kvmux-clipboard/") + config.id;
}

// One piece of a file this computer copied, or its size: whatever the server asks.
void RdpLink::serveFilePiece(const CLIPRDR_FILE_CONTENTS_REQUEST *request)
{
	CLIPRDR_FILE_CONTENTS_RESPONSE answer = {};
	answer.common.msgType = CB_FILECONTENTS_RESPONSE;
	answer.common.msgFlags = CB_RESPONSE_FAIL;
	answer.streamId = request->streamId;
	QByteArray piece;
	const int index = int(request->listIndex);
	if (clipboardSends && filesCross() && request->listIndex < UINT32(sent.size()) && !sent[index].folder) {
		if (request->dwFlags & FILECONTENTS_SIZE) {
			piece.resize(8);
			qToLittleEndian<quint64>(quint64(QFileInfo(sent[index].path).size()), reinterpret_cast<uchar *>(piece.data()));
			answer.common.msgFlags = CB_RESPONSE_OK;
		} else {
			if (sentOpen != index) {
				sentFile.close();
				sentFile.setFileName(sent[index].path);
				sentOpen = sentFile.open(QIODevice::ReadOnly) ? index : -1;
			}
			const qint64 position = qint64((quint64(request->nPositionHigh) << 32) | request->nPositionLow);
			if (sentOpen == index && sentFile.seek(position)) {
				piece = sentFile.read(qMin(request->cbRequested, kLargestPiece));
				answer.common.msgFlags = CB_RESPONSE_OK;
			}
		}
	}
	answer.cbRequested = UINT32(piece.size());
	answer.requestedData = reinterpret_cast<const BYTE *>(piece.constData());
	answer.common.dataLen = 4 + answer.cbRequested;
	clipboard->ClientFileContentsResponse(clipboard, &answer);
}

// The server copied files, and this is their list: fetch them all now. This computer's
// clipboard can only hold files that exist, so they cannot wait for a paste as the server's do.
void RdpLink::startFetch(const QByteArray &list)
{
	bool ok = false;
	QList<ClipFile> files = filesFromList(list, &ok);
	if (!ok || files.isEmpty()) {
		if (!ok)
			say(RdpDevice::tr("The remote desktop's list of copied files could not be used"));
		return;
	}
	qint64 total = 0;
	for (const ClipFile &file : std::as_const(files))
		total += qMax<qint64>(file.size, 0);
	if (fetchLimit > 0 && total > fetchLimit) {
		say(RdpDevice::tr("The files copied on the remote desktop were not fetched: %1 is more than this device's limit of %2")
				.arg(QLocale().formattedDataSize(total), QLocale().formattedDataSize(fetchLimit)));
		return;
	}
	fetchFolder = clipboardFolder() + QLatin1Char('/') + QString::number(++fetchCount);
	if (!QDir().mkpath(fetchFolder)) {
		say(RdpDevice::tr("No folder for the copied files: %1").arg(QDir::toNativeSeparators(fetchFolder)));
		return;
	}
	for (ClipFile &file : files)
		file.path = fetchFolder + QLatin1Char('/') + QString(file.name).replace(QLatin1Char('\\'), QLatin1Char('/'));
	fetched = files;
	fetchIndex = 0;
	fetchOffset = 0;
	++fetchStream;
	if (total > 4 * 1024 * 1024)
		say(RdpDevice::tr("Fetching %1 copied on the remote desktop...").arg(QLocale().formattedDataSize(total)));
	fetchOn();
}

// Asks for the next piece, or finishes when there is none.
UINT RdpLink::fetchOn()
{
	while (fetchIndex >= 0 && fetchIndex < fetched.size()) {
		const ClipFile &file = fetched[fetchIndex];
		bool failed = false;
		if (file.folder) {
			failed = !QDir().mkpath(file.path);
		} else if (!fetchFile.isOpen()) {
			fetchFile.setFileName(file.path);
			failed = !QDir().mkpath(QFileInfo(file.path).path()) || !fetchFile.open(QIODevice::WriteOnly);
		}
		if (failed) {
			endFetch(false);
			say(RdpDevice::tr("The copied files could not be written to %1").arg(QDir::toNativeSeparators(fetchFolder)));
			return CHANNEL_RC_OK;
		}
		if (!file.folder && (file.size < 0 || fetchOffset < file.size)) {
			CLIPRDR_FILE_CONTENTS_REQUEST request = {};
			request.common.msgType = CB_FILECONTENTS_REQUEST;
			request.streamId = fetchStream;
			request.listIndex = UINT32(fetchIndex);
			request.dwFlags = FILECONTENTS_RANGE;
			request.nPositionLow = UINT32(quint64(fetchOffset) & 0xffffffff);
			request.nPositionHigh = UINT32(quint64(fetchOffset) >> 32);
			request.cbRequested = file.size < 0 ? kFilePiece : UINT32(qMin<qint64>(kFilePiece, file.size - fetchOffset));
			return clipboard->ClientFileContentsRequest(clipboard, &request);
		}
		if (fetchFile.isOpen()) {
			fetchFile.flush(); // or the last write comes after the time is set, and resets it
			if (file.modified.isValid())
				fetchFile.setFileTime(file.modified, QFileDevice::FileModificationTime);
			fetchFile.close();
		}
		++fetchIndex;
		fetchOffset = 0;
	}
	if (fetchIndex >= 0)
		endFetch(true);
	return CHANNEL_RC_OK;
}

// With everything fetched, the copied files and folders go to the device, and from there to
// this computer's clipboard; what is inside the folders comes with them. Given up, they go.
void RdpLink::endFetch(bool complete)
{
	if (fetchIndex < 0)
		return;
	fetchFile.close();
	fetchIndex = -1;
	if (complete) {
		QStringList paths;
		for (const ClipFile &file : std::as_const(fetched)) {
			if (!file.name.contains(QLatin1Char('\\')))
				paths.append(file.path);
		}
		post([paths](RdpDevice *device) { emit device->clipboardFilesReceived(paths); });
	} else {
		QDir(fetchFolder).removeRecursively();
	}
	fetched.clear();
}

void RdpLink::channelDisconnected(void *context, const ChannelDisconnectedEventArgs *e)
{
	if (strcmp(e->name, DISP_DVC_CHANNEL_NAME) == 0) {
		of(static_cast<rdpContext *>(context))->display = nullptr;
		return;
	}
	if (strcmp(e->name, CLIPRDR_SVC_CHANNEL_NAME) != 0) {
		freerdp_client_OnChannelDisconnectedEventHandler(context, e);
		return;
	}
	RdpLink *link = of(static_cast<rdpContext *>(context));
	link->clipboard = nullptr;
	link->endFetch(false);
	link->sentFile.close();
	link->sentOpen = -1;
}

// Asks the server for the screen size the device wants now. The server answers by resizing
// the desktop, which arrives like any other change of the picture.
void RdpLink::sendScreenSize()
{
	QSize size;
	int scale = 100;
	{
		std::lock_guard lock(mutex);
		size = screenSize.isEmpty() ? configuredSize : screenSize;
		scale = screenScale;
	}
	DispClientContext *display = this->display.load();
	if (!display || !live || !live->gdi || size.isEmpty())
		return;
	// What the protocol allows: 200 to 8192, an even width, and a scale of 100 to 500.
	const int width = qBound(200, size.width(), 8192) & ~1, height = qBound(200, size.height(), 8192);
	rdp_update_lock(live->update); // as FreeRDP does where it resizes the buffer
	const bool same = width == live->gdi->width && height == live->gdi->height && scale == sentScale;
	rdp_update_unlock(live->update);
	if (same) {
		sizeAwaited = false;
		return;
	}
	DISPLAY_CONTROL_MONITOR_LAYOUT layout = {};
	layout.Flags = DISPLAY_CONTROL_MONITOR_PRIMARY;
	layout.Width = UINT32(width);
	layout.Height = UINT32(height);
	layout.DesktopScaleFactor = UINT32(qBound(100, scale, 500));
	layout.DeviceScaleFactor = 100;
	if (display->SendMonitorLayout(display, 1, &layout) == CHANNEL_RC_OK) {
		sentScale = scale;
		sizeAwaited = true;
		sinceSizeSent.start();
	}
}

// Tells the server what this computer's clipboard has for it: text, a picture, files, or nothing.
void RdpLink::offerClipboard()
{
	if (!clipboard)
		return;
	CLIPRDR_FORMAT format = {};
	if (clipboardSends) {
		std::lock_guard lock(mutex);
		if (!clipboardText.isEmpty())
			format.formatId = kUnicodeText;
		else if (clipboardImages && !clipboardImage.isEmpty())
			format.formatId = kDib;
		else if (filesCross() && !clipboardPaths.isEmpty()) {
			format.formatId = kFileList;
			format.formatName = const_cast<char *>(kFileListName); // only read
		}
	}
	CLIPRDR_FORMAT_LIST list = {};
	list.common.msgType = CB_FORMAT_LIST;
	list.numFormats = format.formatId ? 1 : 0;
	list.formats = format.formatId ? &format : nullptr;
	clipboard->ClientFormatList(clipboard, &list);
}

BOOL RdpLink::beginPaint(rdpContext *context)
{
	context->gdi->primary->hdc->hwnd->invalid->null = TRUE;
	return TRUE;
}

BOOL RdpLink::endPaint(rdpContext *context)
{
	if (!context->gdi->primary->hdc->hwnd->invalid->null)
		of(context)->dirty = of(context)->painted = true;
	return TRUE;
}

BOOL RdpLink::desktopResize(rdpContext *context)
{
	const rdpSettings *settings = context->settings;
	return gdi_resize(context->gdi, freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth),
		freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight));
}

// FreeRDP asks here about a certificate that does not verify. Only the one this device is
// trusted with passes, and for this connection only: FreeRDP's own list of known machines is
// not written. A refusal goes to the device, which lets a front end ask the person.
DWORD RdpLink::verifyCertificate(freerdp *instance, const char *, UINT16, const char *commonName, const char *,
	const char *issuer, const char *fingerprint, DWORD flags)
{
	RdpLink *link = of(instance->context);
	QByteArray sha256;
	QStringList lines;
	lines << QStringLiteral("Issued to: %1").arg(QString::fromUtf8(commonName));
	if (flags & VERIFY_CERT_FLAG_FP_IS_PEM) {
		const QList<QSslCertificate> certificates = QSslCertificate::fromData(QByteArray(fingerprint), QSsl::Pem);
		if (!certificates.isEmpty()) {
			const QSslCertificate &shown = certificates.first();
			sha256 = shown.digest(QCryptographicHash::Sha256);
			lines << QStringLiteral("Issued by: %1").arg(shown.issuerInfo(QSslCertificate::CommonName).join(QStringLiteral(", ")));
			lines << QStringLiteral("Valid until: %1").arg(QLocale().toString(shown.expiryDate().toLocalTime(), QLocale::ShortFormat));
		}
	} else {
		sha256 = QByteArray::fromHex(QByteArray(fingerprint).replace(':', ""));
		lines << QStringLiteral("Issued by: %1").arg(QString::fromUtf8(issuer));
	}
	if (!sha256.isEmpty() && sha256 == link->config.tlsFingerprint)
		return 2; // accepted, for this connection

	lines << QStringLiteral("SHA-256: %1").arg(formatFingerprint(sha256));
	QStringList problems;
	if (flags & VERIFY_CERT_FLAG_CHANGED)
		problems << QStringLiteral("The certificate is not the one seen before");
	if (flags & VERIFY_CERT_FLAG_MISMATCH)
		problems << QStringLiteral("The certificate is for another name");
	if (problems.isEmpty())
		problems << QStringLiteral("The certificate does not verify (self-signed, or from an unknown issuer)");
	lines << QStringLiteral("Problem: %1").arg(problems.join(QStringLiteral("; ")));

	link->certificateRefused = true;
	link->post([sha256, details = lines.join(QLatin1Char('\n'))](RdpDevice *device) {
		emit device->certificateRejected(sha256, details);
	});
	return 0;
}

DWORD RdpLink::verifyChangedCertificate(freerdp *instance, const char *host, UINT16 port, const char *commonName,
	const char *subject, const char *issuer, const char *fingerprint, const char *, const char *, const char *, DWORD flags)
{
	return verifyCertificate(instance, host, port, commonName, subject, issuer, fingerprint, flags | VERIFY_CERT_FLAG_CHANGED);
}

bool RdpLink::configure(rdpSettings *settings)
{
	// "DOMAIN\user" is a domain account; anything else goes as it is ("user", "user@domain").
	QString user = config.user, domain;
	if (const qsizetype slash = user.indexOf(QLatin1Char('\\')); slash > 0) {
		domain = user.left(slash);
		user = user.mid(slash + 1);
	}
	// "size" is "<width>x<height>"; empty or "window" starts with the usual size (a window that
	// shows the desktop asks for its own right away). "width" and "height" are the older names.
	int width = 0, height = 0;
	const QStringList size = config.extra.value(QStringLiteral("size")).toString().toLower().split(QLatin1Char('x'));
	if (size.size() == 2) {
		width = size.at(0).trimmed().toInt();
		height = size.at(1).trimmed().toInt();
	} else {
		width = config.extra.value(QStringLiteral("width")).toString().toInt();
		height = config.extra.value(QStringLiteral("height")).toString().toInt();
	}
	if (width < 640 || width > 8192)
		width = 1920;
	if (height < 480 || height > 8192)
		height = 1080;

	bool ok = true;
	ok = ok && freerdp_settings_set_string(settings, FreeRDP_ServerHostname, config.url.host().toUtf8().constData());
	ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_ServerPort, UINT32(config.url.port(3389)));
	ok = ok && freerdp_settings_set_string(settings, FreeRDP_Username, user.toUtf8().constData());
	ok = ok && freerdp_settings_set_string(settings, FreeRDP_Password, config.password.toUtf8().constData());
	if (!domain.isEmpty())
		ok = ok && freerdp_settings_set_string(settings, FreeRDP_Domain, domain.toUtf8().constData());
	// The settings of a fast network: full colour, and the graphics pipeline with its codecs.
	ok = ok && freerdp_set_connection_type(settings, CONNECTION_TYPE_LAN);
	configuredSize = QSize(width, height);
	{
		// A size asked for before this connection: start with it.
		std::lock_guard lock(mutex);
		if (!screenSize.isEmpty()) {
			width = qBound(200, screenSize.width(), 8192) & ~1;
			height = qBound(200, screenSize.height(), 8192);
			sentScale = screenScale;
			ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor, UINT32(qBound(100, screenScale, 500)));
			ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor, 100);
		}
	}
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_SupportDisplayControl, TRUE);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_DynamicResolutionUpdate, TRUE);
	ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, UINT32(width));
	ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, UINT32(height));
	ok = ok && freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_SoftwareGdi, TRUE);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, TRUE);
	// FreeRDP would run each channel on a thread of its own. Here they all run on this link's
	// thread, where their data arrives, so the clipboard's, the sound's and the display's callbacks
	// need no locks among themselves.
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_SynchronousStaticChannels, TRUE);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_SynchronousDynamicChannels, TRUE);
	const QString sharing = config.extra.value(QStringLiteral("clipboard")).toString().trimmed().toLower();
	clipboardSends = sharing.isEmpty() || sharing == QLatin1String("send") || sharing == QLatin1String("both");
	clipboardReceives = sharing == QLatin1String("receive") || sharing == QLatin1String("both");
	const QString shared = config.extra.value(QStringLiteral("clipboard_images")).toString().trimmed().toLower();
	clipboardFiles = shared == QLatin1String("files");
	clipboardImages = clipboardFiles || shared == QLatin1String("yes");
	bool limitOk = false;
	const double megabytes = config.extra.value(QStringLiteral("clipboard_limit")).toString().toDouble(&limitOk);
	fetchLimit = qint64((limitOk && megabytes >= 0 ? megabytes : 256.0) * 1024 * 1024);
	// What earlier connections fetched: this computer's clipboard may still name it, and then
	// has nothing to paste, as after any copy whose files were deleted.
	if (!config.id.isEmpty())
		QDir(clipboardFolder()).removeRecursively();
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_RedirectClipboard, clipboardSends || clipboardReceives ? TRUE : FALSE);
	// The sound comes here, through the channel's old and new form, each with kvmux's player;
	// with "sound" set to "off" it stays at the machine's own speakers.
	sound = config.extra.value(QStringLiteral("sound")).toString().trimmed().toLower() != QLatin1String("off");
	if (sound) {
		const char *const channel[] = {RDPSND_CHANNEL_NAME, "sys:kvmux"};
		ok = ok && freerdp_client_add_static_channel(settings, 2, channel) && freerdp_client_add_dynamic_channel(settings, 2, channel);
	}
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_AudioPlayback, sound ? TRUE : FALSE);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_CertificateCallbackPreferPEM, TRUE);
	ok = ok && freerdp_settings_set_bool(settings, FreeRDP_IgnoreCertificate, config.verifyTls ? FALSE : TRUE);
	return ok;
}

QString RdpLink::connectError(rdpContext *context) const
{
	if (certificateRefused)
		return RdpDevice::tr("The computer's certificate is not trusted");
	const UINT32 code = freerdp_get_last_error(context);
	switch (code) {
	case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
	case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
	case FREERDP_ERROR_AUTHENTICATION_FAILED:
	case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
		return RdpDevice::tr("Wrong user name or password");
	case FREERDP_ERROR_DNS_NAME_NOT_FOUND:
	case FREERDP_ERROR_DNS_ERROR:
		return RdpDevice::tr("The computer was not found");
	case FREERDP_ERROR_CONNECT_FAILED:
		return RdpDevice::tr("The computer does not answer; is Remote Desktop switched on there?");
	case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED:
		// The computer answered, and the connection ended in the security exchange or the login.
		return RdpDevice::tr("The computer ended the connection while logging in; it may have refused the login");
	case FREERDP_ERROR_SUCCESS:
		return RdpDevice::tr("The connection failed");
	default:
		return QString::fromUtf8(freerdp_get_last_error_string(code));
	}
}

void RdpLink::applyInputs(rdpContext *context)
{
	std::deque<Input> batch;
	{
		std::lock_guard lock(mutex);
		batch.swap(inputs);
	}
	rdpInput *input = context->input;
	const rdpGdi *gdi = context->gdi;
	if (!input || !gdi)
		return;
	for (const Input &in : batch) {
		switch (in.kind) {
		case Input::Key:
			freerdp_input_send_keyboard_event_ex(input, in.down, FALSE, MAKE_RDP_SCANCODE(in.code, in.extended));
			break;
		case Input::Unicode:
			freerdp_input_send_unicode_keyboard_event(input, in.flags, in.code);
			break;
		case Input::Move:
			mouseX = quint16(qBound(0, qRound(in.x * (gdi->width - 1)), gdi->width - 1));
			mouseY = quint16(qBound(0, qRound(in.y * (gdi->height - 1)), gdi->height - 1));
			freerdp_input_send_mouse_event(input, PTR_FLAGS_MOVE, mouseX, mouseY);
			break;
		case Input::Button:
			freerdp_input_send_mouse_event(input, in.flags, mouseX, mouseY);
			break;
		case Input::ExtendedButton:
			freerdp_input_send_extended_mouse_event(input, in.flags, mouseX, mouseY);
			break;
		}
	}
}

void RdpLink::sendFrame(rdpContext *context)
{
	if (framePending.load())
		return;
	// A copy: FreeRDP goes on drawing into its buffer. It draws, and on a new screen size
	// frees and replaces the buffer, under this lock. With the channels on this thread nothing
	// else holds it now; a channel left on a thread of its own would, and without the lock
	// the copy could then read memory that is gone.
	rdp_update_lock(context->update);
	const rdpGdi *gdi = context->gdi;
	QImage picture;
	if (gdi && gdi->primary_buffer)
		picture = QImage(gdi->primary_buffer, gdi->width, gdi->height, qsizetype(gdi->stride), QImage::Format_RGB32).copy();
	dirty = false;
	rdp_update_unlock(context->update);
	if (picture.isNull())
		return;
	framePending = true;
	sinceFrame.restart();
	post([picture](RdpDevice *device) {
		device->m_link->framePending = false;
		if (device->m_videoWanted)
			emit device->videoFrame(VideoFrame(picture));
	});
}

void RdpLink::run()
{
	quietFreeRdpLog();

	RDP_CLIENT_ENTRY_POINTS entry = {};
	entry.Size = sizeof(entry);
	entry.Version = RDP_CLIENT_INTERFACE_VERSION;
	entry.ContextSize = sizeof(RdpContext);
	entry.GlobalInit = []() -> BOOL {
#ifdef _WIN32
		// Windows' sockets must be started by whoever uses them first, which can be FreeRDP.
		WSADATA data;
		return WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
		return TRUE;
#endif
	};
	entry.GlobalUninit = [] {};
	entry.ClientNew = clientNew;
	entry.ClientFree = [](freerdp *, rdpContext *) {};
	entry.ClientStart = [](rdpContext *) -> int { return 0; };
	entry.ClientStop = [](rdpContext *) -> int { return 0; };

	rdpContext *made = freerdp_client_context_new(&entry);
	if (!made || !configure(made->settings)) {
		fail(RdpDevice::tr("FreeRDP did not start"));
		if (made)
			freerdp_client_context_free(made);
		SetEvent(done);
		return;
	}
	reinterpret_cast<RdpContext *>(made)->link = this;
	// Every new context sets FreeRDP's own function again, so this follows each one.
	freerdp_register_addin_provider(loadAddin, 0);
	{
		std::lock_guard lock(mutex);
		live = made; // from here, the device can abort the connection
	}

	freerdp *instance = made->instance;
	if (!stop && !freerdp_connect(instance)) {
		if (!stop)
{
			const UINT32 code = freerdp_get_last_error(made);
			fail(connectError(made), !certificateRefused && (code == FREERDP_ERROR_CONNECT_LOGON_FAILURE
				|| code == FREERDP_ERROR_CONNECT_WRONG_PASSWORD || code == FREERDP_ERROR_AUTHENTICATION_FAILED
				|| code == FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS));
		}
	} else if (!stop) {
		sinceFrame.start();
		while (!stop && !freerdp_shall_disconnect_context(made)) {
			HANDLE handles[MAXIMUM_WAIT_OBJECTS] = {wake};
			const DWORD count = freerdp_get_event_handles(made, &handles[1], MAXIMUM_WAIT_OBJECTS - 1);
			if (count == 0)
				break;
			DWORD wait = INFINITE;
			if (dirty && videoWanted)
				wait = DWORD(qMax<qint64>(1, kFrameInterval - sinceFrame.elapsed()));
			if (sizeAwaited && sizeTries < kSizeTries)
				wait = qMin(wait, DWORD(qMax<qint64>(1, kSizeWait - sinceSizeSent.elapsed())));
			if (WaitForMultipleObjects(count + 1, handles, FALSE, wait) == WAIT_FAILED)
				break;
			ResetEvent(wake);
			if (stop)
				break;
			if (refresh.exchange(false) && painted)
				dirty = true;
			applyInputs(made);
			if (clipboardChanged.exchange(false))
				offerClipboard();
			if (screenSizeChanged.exchange(false)) {
				sizeTries = 0;
				sendScreenSize();
			} else if (sizeAwaited && sizeTries < kSizeTries && sinceSizeSent.elapsed() >= kSizeWait) {
				++sizeTries;
				sendScreenSize(); // finds the size there by now, or asks again
			}
			if (!freerdp_check_event_handles(made))
				break;
			if (dirty && videoWanted && sinceFrame.elapsed() >= kFrameInterval)
				sendFrame(made);
		}
		if (!stop) {
			const UINT32 code = freerdp_get_last_error(made);
			fail(code == FREERDP_ERROR_SUCCESS ? RdpDevice::tr("The computer ended the connection")
			                                  : QString::fromUtf8(freerdp_get_last_error_string(code)));
		}
	}

	{
		std::lock_guard lock(mutex);
		live = nullptr;
	}
	freerdp_disconnect(instance);
	freerdp_client_context_free(made);
	SetEvent(done);
}

RdpDevice::RdpDevice(const DeviceConfig &config, QObject *parent) : Device(config, parent) {}

RdpDevice::~RdpDevice()
{
	// A moment for the thread to leave FreeRDP in order; it ends by itself if it takes longer.
	const std::shared_ptr<RdpLink> link = m_link;
	drop();
	if (link)
		WaitForSingleObject(link->done, 500);
}

Capabilities RdpDevice::capabilities() const
{
	Capabilities can = Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::PasteText | Capability::Clipboard
		| Capability::Resize;
	if (config().extra.value(QStringLiteral("sound")).toString().trimmed().toLower() != QLatin1String("off"))
		can |= Capability::Audio;
	return can;
}

void RdpDevice::setScreenSize(const QSize &size, int scalePercent)
{
	m_screenSize = size;
	m_screenScale = scalePercent;
	if (!m_link)
		return;
	{
		std::lock_guard lock(m_link->mutex);
		m_link->screenSize = size;
		m_link->screenScale = scalePercent;
	}
	m_link->screenSizeChanged = true;
	SetEvent(m_link->wake);
}

void RdpDevice::audioWantedChanged(bool wanted)
{
	if (m_link)
		m_link->audioWanted = wanted;
}

void RdpDevice::open()
{
	if (state() == State::Connecting || state() == State::Connected)
		return;
	drop();
	if (config().url.host().isEmpty()) {
		setState(State::Failed, tr("No address is set for this device"));
		return;
	}
	m_link = std::make_shared<RdpLink>();
	m_link->config = config();
	m_link->device = this;
	m_link->videoWanted = m_videoWanted;
	m_link->audioWanted = audioWanted();
	m_link->screenSize = m_screenSize;
	m_link->screenScale = m_screenScale;
	m_link->clipboardText = m_clipboardText;
	m_link->clipboardImage = m_clipboardImage;
	m_link->clipboardPaths = m_clipboardPaths;
	setState(State::Connecting, tr("Connecting"));
	std::thread([link = m_link] { link->run(); }).detach();
}

void RdpDevice::close()
{
	drop();
	setState(State::Disconnected);
}

// Lets go of the thread: it hears nothing more from here, ends its connection and cleans up.
void RdpDevice::drop()
{
	if (!m_link)
		return;
	{
		std::lock_guard lock(m_link->mutex);
		m_link->device = nullptr;
		m_link->stop = true;
		if (m_link->live)
			freerdp_abort_connect_context(m_link->live);
	}
	SetEvent(m_link->wake);
	m_link.reset();
}

void RdpDevice::startVideo()
{
	m_videoWanted = true;
	if (m_link) {
		m_link->videoWanted = true;
		m_link->refresh = true; // a still desktop sends nothing new
		SetEvent(m_link->wake);
	}
}

void RdpDevice::stopVideo()
{
	m_videoWanted = false;
	if (m_link)
		m_link->videoWanted = false;
}

void RdpDevice::sendKey(quint16 hidUsage, bool down)
{
	quint8 code = 0;
	bool extended = false;
	if (state() != State::Connected || !pcScancodeFromHidUsage(hidUsage, &code, &extended))
		return;
	RdpLink::Input input{RdpLink::Input::Key};
	input.code = code;
	input.extended = extended;
	input.down = down;
	m_link->push(input);
}

void RdpDevice::sendMouseMoveAbsolute(double x, double y)
{
	if (state() != State::Connected)
		return;
	RdpLink::Input input{RdpLink::Input::Move};
	input.x = x;
	input.y = y;
	m_link->push(input);
}

void RdpDevice::sendMouseButton(MouseButton button, bool down)
{
	if (state() != State::Connected)
		return;
	RdpLink::Input input{RdpLink::Input::Button};
	switch (button) {
	case MouseButton::Left: input.flags = PTR_FLAGS_BUTTON1; break;
	case MouseButton::Right: input.flags = PTR_FLAGS_BUTTON2; break;
	case MouseButton::Middle: input.flags = PTR_FLAGS_BUTTON3; break;
	case MouseButton::Back:
	case MouseButton::Forward:
		input.kind = RdpLink::Input::ExtendedButton;
		input.flags = button == MouseButton::Back ? PTR_XFLAGS_BUTTON1 : PTR_XFLAGS_BUTTON2;
		break;
	}
	if (down)
		input.flags |= input.kind == RdpLink::Input::Button ? PTR_FLAGS_DOWN : PTR_XFLAGS_DOWN;
	m_link->push(input);
}

void RdpDevice::sendMouseWheel(int dx, int dy)
{
	if (state() != State::Connected)
		return;
	// One event per step of 120 units; the amount is nine bits, two's complement.
	const auto send = [this](int steps, quint16 axis) {
		RdpLink::Input input{RdpLink::Input::Button};
		input.flags = axis | (steps > 0 ? 0x0078 : (PTR_FLAGS_WHEEL_NEGATIVE | 0x0088));
		for (int step = 0; step < qMin(qAbs(steps), 20); ++step)
			m_link->push(input);
	};
	if (dy)
		send(dy, PTR_FLAGS_WHEEL);
	if (dx)
		send(dx, PTR_FLAGS_HWHEEL);
}

void RdpDevice::setClipboardText(const QString &text)
{
	setClipboard(text, {}, {});
}

void RdpDevice::setClipboardImage(const QImage &image)
{
	setClipboard({}, dibFromImage(image), {});
}

void RdpDevice::setClipboardFiles(const QStringList &paths)
{
	setClipboard({}, {}, paths);
}

// One of the three, or none. Kept for the next connection too.
void RdpDevice::setClipboard(const QString &text, const QByteArray &image, const QStringList &paths)
{
	m_clipboardText = text;
	m_clipboardImage = image;
	m_clipboardPaths = paths;
	if (!m_link)
		return;
	{
		std::lock_guard lock(m_link->mutex);
		// The same files again are a new copy all the same: they may have changed.
		if (paths.isEmpty() && m_link->clipboardPaths.isEmpty() && m_link->clipboardText == text && m_link->clipboardImage == image)
			return;
		m_link->clipboardText = text;
		m_link->clipboardImage = image;
		m_link->clipboardPaths = paths;
	}
	m_link->clipboardChanged = true;
	SetEvent(m_link->wake);
}

// As Unicode characters, which Windows takes whatever the session's keyboard layout is.
void RdpDevice::pasteText(const QString &text)
{
	if (state() != State::Connected)
		return;
	for (const QChar character : text) {
		if (character == QLatin1Char('\r'))
			continue;
		if (character == QLatin1Char('\n')) {
			sendKey(0x28, true); // Enter
			sendKey(0x28, false);
			continue;
		}
		RdpLink::Input input{RdpLink::Input::Unicode};
		input.code = character.unicode();
		m_link->push(input);
		input.flags = KBD_FLAGS_RELEASE;
		m_link->push(input);
	}
}

} // namespace kvmux
