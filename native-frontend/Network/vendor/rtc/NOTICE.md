Native peer runtime
===================

Unmodified node-datachannel 0.33.2 and its Windows x64 prebuilt binding provide
encrypted native data channels inside the supervised networking helper. This is
a third-party binary dependency, not recovered application or audio-engine code.
Source: https://github.com/murat-dogan/node-datachannel/tree/v0.33.2

The MPL 2.0 license is retained at node_modules/node-datachannel/LICENSE.
detect-libc 2.1.2 and its Apache 2.0 license are retained in its package directory.
Only the runtime modules and required package metadata are included. Unused
type declarations, source maps, build tools and alternate entry points are omitted.

dependency-lock.json records exact registry archive SHA-512 identities and SHA-256
hashes of all included runtime files. check-rtc-dependency.py verifies the latter
before a build. No install scripts run when the application starts or is built.
The checked-in binding is Windows x64. The macOS builder retrieves an unmodified
binding for each bundled Node architecture using the versions and archive hashes
in macos-rtc-lock.json. The application relay works if native loading fails.
