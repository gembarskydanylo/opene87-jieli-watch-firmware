import 'dart:typed_data';

/// Qix frame carried on the FD00 service:
/// `[0x9E][sum][flags][cmd][len LE16][payload]`, sum = (flags..payload) & 0xFF.
/// Same framing as jieli-ble-badge-research/tools/qix-ble/qix_ble/frame.py and
/// the firmware's qix_ota_server.c.
class QixFrame {
  static const int magic = 0x9E;
  static const int headerLen = 6;

  final int flags;
  final int cmd;
  final Uint8List payload;

  QixFrame(this.cmd, [List<int> payload = const [], this.flags = 0])
      : payload = Uint8List.fromList(payload);

  Uint8List encode() {
    if (payload.length > 0xFFFF) {
      throw ArgumentError('payload too long: ${payload.length}');
    }
    final out = Uint8List(headerLen + payload.length);
    out[0] = magic;
    out[2] = flags & 0xFF;
    out[3] = cmd & 0xFF;
    out[4] = payload.length & 0xFF;
    out[5] = payload.length >> 8;
    out.setRange(headerLen, out.length, payload);
    var sum = 0;
    for (var i = 2; i < out.length; i++) {
      sum += out[i];
    }
    out[1] = sum & 0xFF;
    return out;
  }

  @override
  String toString() =>
      'Qix(cmd=0x${cmd.toRadixString(16)}, len=${payload.length})';
}

/// Reassembles frames from notification/write fragments, like the firmware's
/// qix_ota_server_rx_feed(): resync on the next 0x9E after a bad checksum and
/// drop everything on overflow.
class QixStreamParser {
  final int maxBuffer;
  final List<int> _buf = [];
  int droppedBytes = 0;

  QixStreamParser({this.maxBuffer = 4096});

  List<QixFrame> feed(List<int> data) {
    if (_buf.length + data.length > maxBuffer) {
      droppedBytes += _buf.length;
      _buf.clear();
    }
    _buf.addAll(data);
    final frames = <QixFrame>[];
    var i = 0;
    while (true) {
      while (i < _buf.length && _buf[i] != QixFrame.magic) {
        i++;
        droppedBytes++;
      }
      if (_buf.length - i < QixFrame.headerLen) break;
      final plen = _buf[i + 4] | (_buf[i + 5] << 8);
      final total = QixFrame.headerLen + plen;
      if (total > maxBuffer) {
        i++;
        droppedBytes++;
        continue;
      }
      if (_buf.length - i < total) break;
      var sum = 0;
      for (var k = i + 2; k < i + total; k++) {
        sum += _buf[k];
      }
      if ((sum & 0xFF) == _buf[i + 1]) {
        frames.add(QixFrame(_buf[i + 3],
            _buf.sublist(i + QixFrame.headerLen, i + total), _buf[i + 2]));
        i += total;
      } else {
        i++;
        droppedBytes++;
      }
    }
    _buf.removeRange(0, i);
    return frames;
  }

  void reset() => _buf.clear();
}

/// Splits an encoded frame into ATT writes no longer than [maxWrite].
List<Uint8List> fragment(Uint8List frame, int maxWrite) {
  if (maxWrite < 1) throw ArgumentError('maxWrite');
  final out = <Uint8List>[];
  for (var o = 0; o < frame.length; o += maxWrite) {
    final end = o + maxWrite < frame.length ? o + maxWrite : frame.length;
    out.add(Uint8List.sublistView(frame, o, end));
  }
  return out;
}
