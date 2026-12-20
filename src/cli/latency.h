// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace kvmux {
class Device;
class VideoFeed;
}

// The "latency" command: moves the mouse between two spots and times how long each move takes to
// show up in the decoded picture. That is the delay of everything but the screen: the network,
// the machine behind the device, the device's capture and encoder, and our decoder.
// Call before the event loop starts; it ends the application when done.
void startLatencyTest(kvmux::Device *device, kvmux::VideoFeed *decoder, int rounds);
