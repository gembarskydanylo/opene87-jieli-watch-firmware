import 'dart:async';
import 'dart:io' show Platform;

import 'package:flutter/services.dart';

class PhoneNotification {
  final bool removed;
  final String key, app, title, body;
  final int category;
  PhoneNotification(this.removed, this.key, this.app, this.title, this.body, this.category);

  /// Stable 32-bit id for the watch derived from the Android notification key.
  int get id {
    var h = 0x811C9DC5;
    for (final c in key.codeUnits) {
      h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF;
    }
    return h;
  }
}

class NowPlaying {
  final int state, volumePct, positionSec, durationSec;
  final String title, artist;
  const NowPlaying(this.state, this.volumePct, this.positionSec, this.durationSec, this.title, this.artist);
  static const none = NowPlaying(0, 0, 0, 0, '', '');
}

/// Phone-side sources. Android: NotificationListenerService + MediaSession
/// (MainActivity.kt). iOS: a third-party app cannot read other apps'
/// notifications or control their playback, so these are empty there; the
/// watch itself must use ANCS/AMS (see MOBILE-CROSSPLATFORM.md §7–8).
abstract class PhoneBridge {
  bool get supportsNotificationForwarding;
  Stream<PhoneNotification> get notifications;
  Stream<NowPlaying> get media;
  Future<bool> notificationAccess();
  Future<void> openNotificationAccess();
  Future<bool> mediaCommand(int cmd);

  factory PhoneBridge.platform() =>
      Platform.isAndroid ? _AndroidBridge() : _NoopBridge();
}

class _AndroidBridge implements PhoneBridge {
  static const _m = MethodChannel('opene87/platform');
  static const _n = EventChannel('opene87/notifications');
  static const _media = EventChannel('opene87/media');

  @override
  bool get supportsNotificationForwarding => true;

  @override
  Stream<PhoneNotification> get notifications => _n.receiveBroadcastStream().map((e) {
        final m = Map<String, dynamic>.from(e as Map);
        return PhoneNotification(m['type'] == 'removed', m['key'] as String, (m['app'] ?? '') as String,
            (m['title'] ?? '') as String, (m['body'] ?? '') as String, (m['category'] ?? 0) as int);
      });

  @override
  Stream<NowPlaying> get media => _media.receiveBroadcastStream().map((e) {
        final m = Map<String, dynamic>.from(e as Map);
        return NowPlaying(m['state'] as int, m['volumePct'] as int, m['positionSec'] as int,
            m['durationSec'] as int, m['title'] as String, m['artist'] as String);
      });

  @override
  Future<bool> notificationAccess() async => (await _m.invokeMethod<bool>('notificationAccess')) ?? false;

  @override
  Future<void> openNotificationAccess() => _m.invokeMethod('openNotificationAccess');

  @override
  Future<bool> mediaCommand(int cmd) async => (await _m.invokeMethod<bool>('mediaCommand', cmd)) ?? false;
}

class _NoopBridge implements PhoneBridge {
  @override
  bool get supportsNotificationForwarding => false;
  @override
  Stream<PhoneNotification> get notifications => const Stream.empty();
  @override
  Stream<NowPlaying> get media => const Stream.empty();
  @override
  Future<bool> notificationAccess() async => false;
  @override
  Future<void> openNotificationAccess() async {}
  @override
  Future<bool> mediaCommand(int cmd) async => false;
}
