# Third-party notices — remote receiver subsystem

This repository is distributed under the GNU General Public License, version 3.

The remote receiver implementation in this branch is adapted from the GPL-3.0
project **SDRIAK** by Bubník and its contributors:

- Project: https://github.com/bubnikv/sdriak
- Source files ported/adapted include the shared remote browser, receiver
  directory providers, remote spectrum/IQ-window primitives, OpenWebRX+ client,
  UberSDR client, KiwiSDR narrow-IQ and server-waterfall protocol support,
  libcurl WebSocket transport, proxy handling, and related session code.
- Existing SDR++ FULL components were retained where they already provided
  equivalent or better behavior, notably its SpyServer VFO+FFT source, KiwiSDR
  AGC controls, geomap implementation, and waterfall rendering path.

The UberSDR PCM-v4 implementation in
`source_modules/ubersdr_source/src/pcm_v4.hpp` includes code adapted from
**madpsy/ka9q_ubersdr**, GPL-3.0, upstream commit
`29093cde`:

- https://github.com/madpsy/ka9q_ubersdr

Original copyright and license notices in individual source files are
retained where supplied. The files in this repository remain subject to
their applicable GPL-3.0 terms; this notice records the upstream origins and
does not replace the notices in those files.
