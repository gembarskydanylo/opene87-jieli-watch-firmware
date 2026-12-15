
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:image_picker/image_picker.dart';

import '../app_state.dart';
import '../ble/link.dart';
import '../protocol/assets.dart';
import '../protocol/dw_protocol.dart';
import 'common.dart';

// Isolate entry points (image work must not block the UI thread).
Blob _photoJob(Uint8List bytes) => encodePhoto(decodeFrames(bytes).first);
Blob _animJob(Uint8List bytes) => encodeAnimation(decodeFrames(bytes));
Blob _faceJob(int preset) => encodeWatchface(items: preset == 0 ? faceDigitalBig : faceAnalogMinimal);

class MediaPage extends StatefulWidget {
  final AppState state;
  const MediaPage({super.key, required this.state});
  @override
  State<MediaPage> createState() => _MediaPageState();
}

class _MediaPageState extends State<MediaPage> {
  double? progress;
  String? job;
  bool cancel = false;

  Future<void> _upload(int slot, Future<Blob?> Function() make) async {
    final c = widget.state.conn.client!;
    await guarded(context, () async {
      setState(() {
        job = 'Підготовка…';
        progress = null;
        cancel = false;
      });
      final blob = await make();
      if (blob == null) return;
      setState(() => job = 'Передача ${blob.kind} (${(blob.length / 1024).toStringAsFixed(0)} КБ) у слот ${slot + 1}');
      final sw = Stopwatch()..start();
      await c.upload(slot, blob,
          onProgress: (s, t) => setState(() => progress = s / t), cancelled: () => cancel);
      await c.refresh();
      if (mounted) toast(context, 'Готово за ${(sw.elapsedMilliseconds / 1000).toStringAsFixed(1)} с');
    });
    if (mounted) setState(() => job = null);
  }

  Future<Uint8List?> _pick() async {
    final x = await ImagePicker().pickImage(source: ImageSource.gallery, requestFullMetadata: false);
    return x?.readAsBytes();
  }

  void _slotMenu(int slot) {
    final c = widget.state.conn.client!;
    showModalBottomSheet(
        context: context,
        builder: (ctx) => SafeArea(
              child: Wrap(children: [
                ListTile(
                    leading: const Icon(Icons.photo),
                    title: const Text('Фото'),
                    onTap: () {
                      Navigator.pop(ctx);
                      _upload(slot, () async {
                        final b = await _pick();
                        return b == null ? null : compute(_photoJob, b);
                      });
                    }),
                ListTile(
                    leading: const Icon(Icons.gif_box),
                    title: const Text('Анімація (GIF / WebP)'),
                    subtitle: c.caps.has(Caps.animation) ? null : const Text('Потрібна прошивка з протоколом v2'),
                    enabled: c.caps.has(Caps.animation),
                    onTap: () {
                      Navigator.pop(ctx);
                      _upload(slot, () async {
                        final b = await _pick();
                        return b == null ? null : compute(_animJob, b);
                      });
                    }),
                for (final p in [0, 1])
                  ListTile(
                      leading: const Icon(Icons.watch_later_outlined),
                      title: Text(p == 0 ? 'Циферблат «Великі цифри»' : 'Циферблат «Мінімал»'),
                      enabled: c.caps.has(Caps.watchface),
                      subtitle: c.caps.has(Caps.watchface) ? null : const Text('Потрібна прошивка з протоколом v2'),
                      onTap: () {
                        Navigator.pop(ctx);
                        _upload(slot, () => compute(_faceJob, p));
                      }),
                ListTile(
                    leading: const Icon(Icons.wallpaper),
                    title: const Text('Зробити фоном циферблата'),
                    onTap: () {
                      Navigator.pop(ctx);
                      guarded(context, () async {
                        final s = WatchSettings.fromHello(c.hello!)
                          ..wallpaper = slot
                          ..face = WatchFace.photo;
                        await c.applySettings(s);
                        await c.refresh();
                        setState(() {});
                      }, ok: 'Фон встановлено');
                    }),
                ListTile(
                    leading: const Icon(Icons.delete_outline),
                    title: const Text('Очистити слот'),
                    onTap: () {
                      Navigator.pop(ctx);
                      guarded(context, () async {
                        await c.deleteSlot(slot);
                        await c.refresh();
                        setState(() {});
                      }, ok: 'Слот очищено');
                    }),
              ]),
            ));
  }

  @override
  Widget build(BuildContext context) {
    final conn = widget.state.conn;
    if (conn.state != LinkState.ready || conn.client == null) return const NeedsWatch();
    final h = conn.hello!;
    return ListView(padding: const EdgeInsets.all(16), children: [
      Text('Слоти годинника (по 200 КБ)', style: Theme.of(context).textTheme.titleMedium),
      for (var s = 0; s < h.slots; s++)
        Card(
          child: ListTile(
            leading: CircleAvatar(child: Text('${s + 1}')),
            title: Text(h.slotUsed(s) ? 'Фото' : 'Порожній або інший вміст'),
            subtitle: Text(h.wallpaper == s ? 'Фон циферблата' : 'Натисніть, щоб змінити'),
            onTap: job == null ? () => _slotMenu(s) : null,
          ),
        ),
      if (job != null) ...[
        const SizedBox(height: 16),
        Text(job!),
        const SizedBox(height: 8),
        LinearProgressIndicator(value: progress),
        TextButton(onPressed: () => cancel = true, child: const Text('Скасувати')),
      ],
      const SizedBox(height: 16),
      const Text(
          'Фото обрізається до кола 360 × 360 і кодується в RGB565 на телефоні. Незавершене завантаження ніколи не стає видимим: заголовок записується останнім після перевірки CRC.'),
    ]);
  }
}
