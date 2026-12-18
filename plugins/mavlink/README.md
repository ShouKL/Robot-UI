# MAVLink plugin

MAVLink 2 protocol plugin for Robot-UI. The plugin uses the official generated
MAVLink C headers (`common` dialect) for framing, parsing and encoding.

## Separation of responsibilities

The plugin owns the protocol and its protocol dictionary:

- comm-configured transport: UDP (bind/auto-peer), TCP client, or serial
  (COM/baud/data bits/stop bits/parity), plus GCS heartbeat and link statistics;
- MAVLink 2 parsing and message encoding;
- the generated protocol dictionary from the official MAVLink XML:
  - messages: name/id, fields, types, array lengths, units and descriptions;
  - commands: `MAV_CMD_*` name/id, description and `param1..param7`
    labels/units/descriptions;
- generic message/command runtime callbacks:
  - read one scalar or text field of the latest received message;
  - send a message from a field/value list;
  - send a `MAV_CMD_*` command as `COMMAND_LONG` from a parameter list.

The plugin does **not** define which fields are exposed, host field names,
channel names, writable fields, actions, custom frames or field editors. It
also does not declare or publish ChannelHub channels.

The host owns the `read` / `writable` selection at the top level of the same
`.protocol` file. It only selects objects from the plugin's protocol dictionary
and adds host-side aliases/conversions.

## Files

A typed protocol is one `.protocol` file. It holds both connection/plugin
settings and the host field selection:

```text
ROV.protocol    # type, comm/link config, plugin settings, read/writable fields
```

`ROV.protocol` contains no `comm.send` / `comm.recv` field definitions:

```yaml
comm:
  link: { transport: udp, host: 127.0.0.1, remote_port: 2200, local_port: 1100 }
  serial: { ... }
type: mavlink
mavlink:
  auto_peer: true
  sysid: 255
  compid: 190
  send_heartbeat: true
```

Transport is chosen only by the host comm config (`comm.link.transport`); the
plugin type page has no transport selector. The shared Protocol editor writes
the selection into `.protocol`, and the plugin reads it on connect:

- `udp`: binds `comm.link.local_port`; `auto_peer` learns the sender or uses
  `comm.link.host:remote_port`;
- `tcp`: connects as a client to `comm.link.host:remote_port` (optional
  `comm.link.local_port` is used as the local bind port);
- `serial`: uses `comm.serial.com_port`, `baud_rate`, `data_bits`, `stop_bits`
  and `parity` (same mapping as the host transport layer).

The top-level `read` / `writable` sections only reference dictionary objects.
There are no byte layouts, headers, checksums, offsets, or custom protocol frames:

```yaml
read:
  - {message: ATTITUDE, field: roll, group: attitude, name: roll_deg, scale: 57.29577951308232}
  - {message: HEARTBEAT, field: base_mode, group: heartbeat, name: armed, bit: 7}
  - {message: HEARTBEAT, field: type, group: heartbeat}
writable:
  - {name: arm, command: MAV_CMD_COMPONENT_ARM_DISARM, field: param1}
  - {name: takeoff, command: MAV_CMD_NAV_TAKEOFF, field: param7}
  - {name: param_set, message: PARAM_SET, field: param_value,
     fixed: {param_id: SYSID_MYGCS, param_type: 9}}
```

Semantics:

- `message` / `field` in `read` reference a dictionary message field. Default
  host id is `<MESSAGE>.<field>`; `group` and `name` are optional host aliases.
- `scale`, `offset` and `bit` are host-side transforms applied after reading
  the raw field. `bit >= 0` extracts one bit as a boolean field.
- `writable` is either a command (`command: MAV_CMD_*` + `field: paramN`) or a
  message (`message: NAME` + `field: field_name`).
- `name` is the host-visible writable field id (for example `ROV/arm`).
- `default` is the initial writable channel value (0 when omitted).
- `fixed` is an optional map of extra command parameters or message fields sent
  together with the writable value. Strings are sent as MAVLink char arrays
  (for example `param_id`); numbers are sent as numeric fields.

The raw protocol type (`type: raw` or no `type`) still uses the legacy
`comm.send` / `comm.recv` custom-frame model; typed protocols ignore those
sections.

## Generated protocol dictionary

`mavlink.cpp` does not hand-write a message or command list. The dictionary is
generated from the official MAVLink XML dialects stored in `plugins/mavlink/dialect/`
(`common.xml`, `standard.xml`, `minimal.xml`):

```powershell
python plugins\mavlink\tools\generate_protocol_dictionary.py
```

Output: `plugins/mavlink/generated/mavlink_dictionary.inc` (currently 235
messages and 171 MAV_CMD commands). Re-run the generator after updating the XML
dialects, then rebuild the plugin. Adding a standard message field/command
requires only updating the XML + generated dictionary, not editing plugin C++
or host C++ mapping code.

The generated headers under `deps/mavlink_c/` are from MAVLink commit
`b9d5792268e13b44aeab9e1a77a5bb7a15bd3e6b`; the vendored XML files were fetched
from MAVLink master commit `ef5e12c9bdff60818a8852897ec794ef698ea630`.
Message names/ids and MAV_CMD names/ids match the generated C headers.

## Data-flow and Logic naming

Channels are declared and published by the host Protocol layer:

```text
<system>/protocol/<protocol-file-stem>/<host-field-id-with-slashes>
```

For the migrated ROV profile (host aliases kept readable):

```text
Beyond/protocol/ROV/attitude/roll_deg
Beyond/protocol/ROV/heartbeat/armed
Beyond/protocol/ROV/status/text
Beyond/protocol/ROV/arm
Beyond/protocol/ROV/takeoff
Beyond/protocol/ROV/param_set
```

Logic uses the same host field names with the file stem as prefix:

```text
read:   ROV.attitude.roll_deg       (Telemetry tab / RX Source node)
write:  ROV.arm                     (Transmit tab / Custom Output target)
```

Without aliases, a field selected from the dictionary gets the canonical host
id `<MESSAGE>.<field>` (for example `ROV/ATTITUDE/roll`). Host aliases only
rename host paths; they never change the wire message.

Output/action values are triggered on change. Logic output, the data-flow write
bar and other plugins all reach the same host writable field. `ProtocolRuntime`
then builds a command or message from the dictionary and calls the plugin's
generic `runtime_send_command` / `runtime_send_message` callback.

Logic **Telemetry** lists the host read-only fields grouped by host field id.
**Transmit** lists the profile's writable fields. **Inputs** lists only physical
`.input` fields. Protocol telemetry is read in Logic through an **RX Source**
node, not through Inputs.

## UI

Open a `.protocol` file whose top-level type is `mavlink` in the Protocol
editor. The host shares the connection block and draws the MAVLink plugin page
(dialect, protocol settings, live status, statistics). Connection and
disconnection are not owned by the editor: they follow the host runtime
lifecycle (`runtime_start` / `runtime_stop`) triggered from the Robot Status
panel or the toolbar; the plugin page has no connect/disconnect button and
never connects just because a file is opened. Below it, the host-owned **Host Profile**
section has three tabs:

- **只读字段**: edit host aliases, unit override, scale/offset/bit, or remove;
- **可写字段**: edit host writable names/defaults and fixed parameters;
- **协议字典**: search the plugin message dictionary and MAV_CMD commands;
  tick a message field to expose it as read-only, or use `+W` to expose a
  numeric scalar message field or a command parameter as writable.

Selections are saved automatically back into the current `.protocol` file; the
plugin's type page itself has no field/action editor.

Simulation/preview shares the same logic and video execution path as a live
run, but for typed protocols it only builds the host field binding. It does
not call `ProtocolRuntime::Start`, so the plugin opens no UDP/TCP/serial
channel and sends no MAVLink command. Only the Run/Connect path starts the
protocol runtime and opens the comm channel.

The **Live Frame** section is shared by raw and typed protocols and reads from
the same ChannelHub values in preview and live mode. For typed protocols it
shows the Host Profile read fields and writable action values (for example a
logic-driven `ROV/arm` value is visible while simulating without any socket).
The **Frame Settings** collapsible section is shared as well: raw protocols
list custom TX/RX frames there, while typed protocols keep the profile's
writable (TX) and read-only (RX) host fields, the MAVLink plugin settings and
the Host Profile dictionary selection together under the same foldout. Live
Frame remains outside the foldout.

The example file is `plugins/mavlink/example.protocol`.

## Build

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Enterprise\MSBuild\Current\Bin\MSBuild.exe' `
  plugins\mavlink\mavlink.vcxproj /p:Configuration=Debug /p:Platform=x64
```

Output: `plugins\mavlink\Debug\mavlink.ruiplug`. Plugin ID: `com.robotui.mavlink`.

## Scope / next steps

- TCP is client mode only (matching the host transport layer; no listen mode);
- numeric array fields are in the dictionary but are not exposed as scalar
  host fields; char arrays are supported as text read fields and fixed/string
  send fields;
- `custom_xml` is stored, but runtime decoding/encoding still uses the built-in
  `common` headers. Loading a custom dialect requires regenerating headers and
  the protocol dictionary;
- command sending currently encodes `COMMAND_LONG` (parameters `param1..param7`).
