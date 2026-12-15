import 'dart:async';

import '../platform/phone_bridge.dart';
import '../protocol/dw_protocol.dart';
import 'watch_client.dart';

/// Forwards phone notifications and now-playing state to the watch and turns
/// watch button events into media commands. Only active when the firmware
/// reports the matching v2 capability.
class Forwarder {
  final PhoneBridge bridge;
  final Set<String> mutedApps;
  bool enabled;
  WatchClient? _client;
  final List<StreamSubscription> _subs = [];
  NowPlaying _lastMedia = NowPlaying.none;
  int forwarded = 0;

  Forwarder(this.bridge, {this.enabled = true, Set<String>? mutedApps}) : mutedApps = mutedApps ?? {};

  void attach(WatchClient c) {
    detach();
    _client = c;
    _subs.add(bridge.notifications.listen(_onNotification));
    _subs.add(bridge.media.listen(_onMedia));
    _subs.add(c.events.listen(_onWatchEvent));
  }

  void detach() {
    for (final s in _subs) {
      s.cancel();
    }
    _subs.clear();
    _client = null;
  }

  Future<void> _onNotification(PhoneNotification n) async {
    final c = _client;
    if (!enabled || c == null || !c.caps.has(Caps.notifications)) return;
    if (mutedApps.contains(n.app)) return;
    try {
      if (n.removed) {
        await c.removeNotification(n.id);
      } else {
        final cat = n.category < NotifyCategory.values.length ? NotifyCategory.values[n.category] : NotifyCategory.other;
        await c.postNotification(ExtPayload.notifyPost(
            id: n.id, category: cat, app: n.app, title: n.title, body: n.body));
        forwarded++;
      }
    } on WatchError {
      // Watch busy/out of range: notifications are best effort.
    }
  }

  Future<void> _onMedia(NowPlaying m) async {
    _lastMedia = m;
    final c = _client;
    if (c == null || !c.caps.has(Caps.music)) return;
    try {
      await c.musicState(ExtPayload.musicState(
          state: m.state,
          volumePct: m.volumePct,
          positionSec: m.positionSec,
          durationSec: m.durationSec,
          title: m.title,
          artist: m.artist));
    } on WatchError {
      // ignore
    }
  }

  Future<void> _onWatchEvent(WatchEvent e) async {
    if (e.sub == Ext.evMusicCmd && e.payload.isNotEmpty) {
      await bridge.mediaCommand(e.payload[0]);
    } else if (e.sub == Ext.evFindPhone) {
      // UI layer shows an alert; kept out of the forwarder.
    }
  }

  NowPlaying get lastMedia => _lastMedia;
}
