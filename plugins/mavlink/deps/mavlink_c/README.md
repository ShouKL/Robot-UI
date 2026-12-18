# MAVLink generated C headers

This directory contains the C headers generated from the official MAVLink
`common.xml` dialect:

- `common/`, `standard/`, `minimal/` — generated dialect headers;
- `protocol.h`, `mavlink_helpers.h`, `checksum.h`, etc. — shared headers.

The plugin includes it as:

```cpp
#define MAVLINK_USE_MESSAGE_INFO
#include <common/mavlink.h>
```

## Provenance

- MAVLink source: `https://github.com/mavlink/mavlink`
- MAVLink commit used to generate these headers: `b9d5792268e13b44aeab9e1a77a5bb7a15bd3e6b`
- pymavlink submodule commit: `1aa625b34ee7038b8a34671931ab9c55455197c0`
- Dialect: `common.xml` (includes `standard.xml` and `minimal.xml`)
- Generator: pymavlink `mavgen --lang=C --wire-protocol=2.0`

The headers were generated with:

```bash
python -m pymavlink.tools.mavgen \
  --lang=C \
  --wire-protocol=2.0 \
  --output plugins/mavlink/deps/mavlink_c \
  <mavlink-repo>/message_definitions/v1.0/common.xml
```

`pymavlink` must be importable (for example by adding the MAVLink checkout to
`PYTHONPATH`, or by installing `pymavlink`). The generator itself and the
generated headers are covered by the license terms in `COPYING`; the generated
headers are subject to the MIT exception described there.

## Regeneration

Use the helper script from the repository root:

```powershell
powershell -File plugins\mavlink\tools\generate_mavlink_headers.ps1 `
  -MavlinkRepo "C:\path\to\mavlink"
```

The script uses the official `mavgen` and does not modify the MAVLink XML.
