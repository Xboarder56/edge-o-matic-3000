# WebSocket stress tests

Regression tests for the network stability fixes in 2.1.0-rc.2. They run against a live device
over Wi-Fi. Requires Python 3 and `pip install websockets`.

```sh
python3 ws_probe.py <device-ip>          # one command round trip
python3 ws_cycle.py <device-ip> 30       # A: connect/command/close cycles (socket leak)
python3 ws_stall.py <device-ip> 40 &     # B: subscriber that stops reading...
python3 ws_latency.py <device-ip> 38     #    ...while measuring other clients' latency
python3 ws_flood.py <device-ip> 10       # C: more sessions than slots, dropped abruptly
python3 ws_rc3.py <device-ip>            # rc.3 API: ping/pong, close, streamReadings false,
                                         #   streamEvents, denials, setMode validation
python3 ws_rc5.py <device-ip>            # rc.5 API: getState, resetDenials, setLock/lock_changed,
                                         #   pluginList/pluginEvent, getDevices, config_changed
python3 doc_check.py                     # no device: doc/WebSocket.md against the code
                                         #   (commands, features, getState, readings, events, codes)
python3 ws_contract.py <device-ip> --check golden/v1-2.1.0.json   # reply shapes against 2.1.0
python3 ws_contract.py <device-ip> --rates                        # streamReadings {"hz": N}
python3 ws_contract.py <device-ip> --marks                        # "mark" command and event
                                         #   (writes mark7-9 into a recording if one is running)
python3 ws_contract.py <device-ip> --limits                       # nesting and frame-size limits
                                         #   (2.1.1-dev.13 or later; refuses to probe older builds)
python3 ws_contract.py <device-ip> --readings                     # seq, sampleMs, threshold, ctl...
                                         #   (read-only; during a session it checks denials too)
python3 ws_contract.py <device-ip> --plugin-install               # what pluginInstall refuses
                                         #   (installs nothing; leaves an empty folder
                                         #   /plugins/ws-contract-test; needs manual mode, motor off)
python3 ws_contract.py <device-ip> --logs                         # logList / logGet (read-only;
                                         #   reads one recording twice in manual mode, motor off,
                                         #   no recording running; otherwise checks the refusal)
python3 ws_contract.py <device-ip> --recording                    # recordingStart / recordingStop
                                         #   (leaves one short recording on the card; with a
                                         #   recording already running only checks a start)
python3 ws_contract.py <device-ip> --schema                       # configSchema against configList
                                         #   (read-only)
python3 ws_contract.py <device-ip> --serial                       # serialCmd and Remote Console
                                         #   (read-only; with Remote Console off it checks that
                                         #   every command is refused and that configSet cannot
                                         #   turn it on; turn it on at the device, Networking >
                                         #   Remote Console, and run it again for the commands)
```

Expected on 2.1.0-rc.2 or later: every cycle succeeds, no latency probe fails during the
stalled-reader test (round trips well under 1 s), and the device stays reachable after the flood.
On 2.1.0-rc.1, `ws_cycle.py` fails from the third connection (`accept` returns ENFILE) and
`ws_stall.py` freezes the device's main loop for ~5 s per readings broadcast.
