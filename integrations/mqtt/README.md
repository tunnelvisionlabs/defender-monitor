# MQTT and Home Assistant

This directory has no publisher, discovery payloads, topic schema, or Home
Assistant custom component. The firmware can save broker settings through
[USB setup](../../docs/device-setup.md), but it does not connect to a broker or
publish panel readings.

The integration boundary is Home Assistant's existing
[MQTT integration](https://www.home-assistant.io/integrations/mqtt/), using an
owner-managed broker. Reporting requirements and acceptance criteria are tracked
in [Story #7](https://github.com/tunnelvisionlabs/defender-monitor/issues/7).

Broker permissions must be limited to the monitor's needs. Topic ownership and
whether separate monitor diagnostics need a linked device are still unspecified
design inputs.
