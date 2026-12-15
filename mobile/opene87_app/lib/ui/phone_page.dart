import 'dart:io' show Platform;

import 'package:flutter/material.dart';

import '../app_state.dart';
import '../ble/link.dart';
import '../protocol/dw_protocol.dart';
import 'common.dart';

class PhonePage extends StatefulWidget {
  final AppState state;
  const PhonePage({super.key, required this.state});
  @override
  State<PhonePage> createState() => _PhonePageState();
}

class _PhonePageState extends State<PhonePage> {
  bool? access;

  @override
  void initState() {
    super.initState();
    _check();
  }

  Future<void> _check() async {
    final a = await widget.state.bridge.notificationAccess();
    if (mounted) setState(() => access = a);
  }

  @override
  Widget build(BuildContext context) {
    final st = widget.state;
    final c = st.conn.state == LinkState.ready ? st.conn.client : null;
    final caps = c?.caps;
    return ListView(padding: const EdgeInsets.all(16), children: [
      Text('Сповіщення', style: Theme.of(context).textTheme.titleMedium),
      if (st.bridge.supportsNotificationForwarding) ...[
        ListTile(
          leading: Icon(access == true ? Icons.check_circle : Icons.notifications_off),
          title: Text(access == true ? 'Доступ до сповіщень надано' : 'Потрібен доступ до сповіщень'),
          subtitle: const Text('Android: Налаштування → Доступ до сповіщень → OpenE87'),
          trailing: TextButton(
              onPressed: () async {
                await st.bridge.openNotificationAccess();
              },
              child: const Text('Відкрити')),
        ),
        SwitchListTile(
          title: const Text('Пересилати на годинник'),
          subtitle: Text(caps == null
              ? 'Годинник не підключено'
              : caps.has(Caps.notifications)
                  ? 'Переслано: ${st.forwarder.forwarded}'
                  : 'Прошивка годинника ще не має екрана сповіщень (протокол v2)'),
          value: st.forwarder.enabled,
          onChanged: (v) => setState(() => st.forwarder.enabled = v),
        ),
      ] else
        ListTile(
          leading: const Icon(Icons.info_outline),
          title: Text(Platform.isIOS ? 'iPhone: сповіщення через Apple ANCS' : 'Недоступно на цій платформі'),
          subtitle: const Text(
              'iOS не дозволяє застосункам читати чужі сповіщення. Годинник отримує їх напряму від iPhone через сервіс ANCS після сполучення (pairing) у налаштуваннях Bluetooth. Це потребує підтримки ANCS у прошивці.'),
        ),
      const Divider(height: 32),
      Text('Музика', style: Theme.of(context).textTheme.titleMedium),
      Text(st.bridge.supportsNotificationForwarding
          ? 'Android: стан відтворення береться з активної медіасесії, кнопки годинника керують будь-яким плеєром.'
          : 'iPhone: керування музикою можливе лише через Apple Media Service (AMS) у прошивці годинника.'),
      if (st.bridge.supportsNotificationForwarding)
        Wrap(spacing: 8, children: [
          IconButton(onPressed: () => st.bridge.mediaCommand(MusicCmd.previous.index), icon: const Icon(Icons.skip_previous)),
          IconButton(onPressed: () => st.bridge.mediaCommand(MusicCmd.playPause.index), icon: const Icon(Icons.play_arrow)),
          IconButton(onPressed: () => st.bridge.mediaCommand(MusicCmd.next.index), icon: const Icon(Icons.skip_next)),
        ]),
      const Divider(height: 32),
      ListTile(
        leading: const Icon(Icons.vibration),
        title: const Text('Знайти годинник'),
        enabled: caps?.has(Caps.findWatch) ?? false,
        onTap: () => guarded(context, () => c!.findWatch(true), ok: 'Сигнал надіслано'),
      ),
      const ListTile(
        leading: Icon(Icons.sports_esports),
        title: Text('Ігри та годинник без телефона'),
        subtitle: Text(
            'Час (RTC), секундомір, таймер, галерея й ігри (Орбіта, Змійка, 2048) працюють на годиннику автономно. Телефон потрібен лише для синхронізації та передачі файлів.'),
      ),
    ]);
  }
}
