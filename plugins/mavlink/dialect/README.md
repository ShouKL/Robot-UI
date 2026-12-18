# MAVLink dialect sources

These XML files are vendored from the official
[`mavlink/mavlink`](https://github.com/mavlink/mavlink) message definitions
(`message_definitions/v1.0/`):

- `common.xml`
- `standard.xml`
- `minimal.xml`

Fetched from MAVLink master commit `ef5e12c9bdff60818a8852897ec794ef698ea630`.
They are data sources only; runtime framing still uses the generated C headers
in `../deps/mavlink_c` (generated at commit
`b9d5792268e13b44aeab9e1a77a5bb7a15bd3e6b`).

After updating these files, regenerate the plugin dictionary:

```powershell
python ..\tools\generate_protocol_dictionary.py
```

The generated dictionary (`../generated/mavlink_dictionary.inc`) is compiled
into the plugin and exposed through the host protocol-dictionary ABI. Do not
add field or command mappings by hand in `mavlink.cpp`.

MAVLink XML definitions are distributed under the MAVLink project's MIT
license; see the upstream repository for details.
