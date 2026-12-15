import 'package:flutter/material.dart';

import '../app_state.dart';
import '../ble/link.dart';
import '../protocol/dw_protocol.dart';
import 'common.dart';

class SettingsPage extends StatefulWidget {
  final AppState state;
  const SettingsPage({super.key, required this.state});
  @override
  State<SettingsPage> createState() => _SettingsPageState();
}

class _SettingsPageState extends State<SettingsPage> {
  WatchSettings? s;
  bool sleepOn = false;
  TimeOfDay sleepStart = const TimeOfDay(hour: 23, minute: 0), sleepEnd = const TimeOfDay(hour: 7, minute: 0);
  int nightBrightness = 0;

  Future<void> _apply() async {
    final c = widget.state.conn.client!;
    await guarded(context, () async {
      await c.applySettings(s!);
      await c.refresh();
    }, ok: 'Збережено на годиннику');
  }

  @override
  Widget build(BuildContext context) {
    final conn = widget.state.conn;
    if (conn.state != LinkState.ready || conn.client == null) return const NeedsWatch();
    final c = conn.client!;
    s ??= WatchSettings.fromHello(c.hello!);
    final st = s!;
    return ListView(padding: const EdgeInsets.all(16), children: [
      Text('Яскравість: ${brightnessPct[st.brightnessIdx]}%'),
      Slider(
          value: st.brightnessIdx.toDouble(),
          max: 4,
          divisions: 4,
          onChanged: (v) => setState(() => st.brightnessIdx = v.round()),
          onChangeEnd: (_) => _apply()),
      const Text('Нижче 15% заряду годинник сам обмежує яскравість до 30%.', style: TextStyle(fontSize: 12)),
      const SizedBox(height: 12),
      Text('Вимкнення екрана (сон) через ${timeoutSec[st.timeoutIdx]} с'),
      SegmentedButton<int>(
        segments: [for (var i = 0; i < 4; i++) ButtonSegment(value: i, label: Text('${timeoutSec[i]} с'))],
        selected: {st.timeoutIdx},
        onSelectionChanged: (v) {
          setState(() => st.timeoutIdx = v.first);
          _apply();
        },
      ),
      const SizedBox(height: 12),
      const Text('Циферблат'),
      SegmentedButton<WatchFace>(
        segments: const [
          ButtonSegment(value: WatchFace.digital, label: Text('Цифровий')),
          ButtonSegment(value: WatchFace.analog, label: Text('Стрілки')),
          ButtonSegment(value: WatchFace.photo, label: Text('Фото')),
        ],
        selected: {st.face},
        onSelectionChanged: (v) {
          setState(() => st.face = v.first);
          _apply();
        },
      ),
      SwitchListTile(
          title: const Text('12-годинний формат'),
          value: st.hour12,
          onChanged: (v) {
            setState(() => st.hour12 = v);
            _apply();
          }),
      ListTile(
        title: Text('Слайд-шоу: ${st.slideshowSec} с'),
        subtitle: Slider(
            value: st.slideshowSec.toDouble(),
            min: 2,
            max: 60,
            divisions: 58,
            onChanged: (v) => setState(() => st.slideshowSec = v.round()),
            onChangeEnd: (_) => _apply()),
      ),
      const Divider(height: 32),
      Text('Нічний режим', style: Theme.of(context).textTheme.titleMedium),
      if (!c.caps.has(Caps.sleepSchedule))
        const Text('Розклад сну потребує прошивки з протоколом v2. Зараз доступне лише вимкнення екрана за тайм-аутом.')
      else ...[
        SwitchListTile(title: const Text('Розклад сну'), value: sleepOn, onChanged: (v) => setState(() => sleepOn = v)),
        ListTile(
            title: Text('З ${sleepStart.format(context)} до ${sleepEnd.format(context)}'),
            trailing: const Icon(Icons.edit),
            onTap: () async {
              final a = await showTimePicker(context: context, initialTime: sleepStart);
              if (a == null || !context.mounted) return;
              final b = await showTimePicker(context: context, initialTime: sleepEnd);
              if (b == null) return;
              setState(() {
                sleepStart = a;
                sleepEnd = b;
              });
            }),
        Text('Нічна яскравість: ${brightnessPct[nightBrightness]}%'),
        Slider(
            value: nightBrightness.toDouble(),
            max: 4,
            divisions: 4,
            onChanged: (v) => setState(() => nightBrightness = v.round())),
        FilledButton(
            onPressed: () => guarded(
                context,
                () => c.sleepSchedule(ExtPayload.sleepSchedule(
                    enabled: sleepOn,
                    startMin: sleepStart.hour * 60 + sleepStart.minute,
                    endMin: sleepEnd.hour * 60 + sleepEnd.minute,
                    nightBrightnessIdx: nightBrightness)),
                ok: 'Розклад сну збережено'),
            child: const Text('Зберегти розклад')),
      ],
    ]);
  }
}
