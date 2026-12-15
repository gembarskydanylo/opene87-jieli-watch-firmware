import 'package:opene87_watch/protocol/dw_protocol.dart';
import 'package:opene87_watch/protocol/tz.dart';
import 'package:flutter_test/flutter_test.dart';

int utcOf(int y, int m, int d, [int h = 0]) => DateTime.utc(y, m, d, h).millisecondsSinceEpoch ~/ 1000;

// Southern-hemisphere zone (Sydney): +10, DST +1 from 1st Sunday Oct 02:00
// local to 1st Sunday Apr 03:00 local. Not representable by the firmware.
int sydney(int utc) {
  final y = DateTime.fromMillisecondsSinceEpoch(utc * 1000, isUtc: true).year;
  DateTime firstSunday(int yy, int m) {
    var d = DateTime.utc(yy, m, 1);
    while (d.weekday != DateTime.sunday) {
      d = d.add(const Duration(days: 1));
    }
    return d;
  }

  final endDst = firstSunday(y, 4).add(const Duration(hours: 3 - 11)).millisecondsSinceEpoch ~/ 1000;
  final startDst = firstSunday(y, 10).add(const Duration(hours: 2 - 10)).millisecondsSinceEpoch ~/ 1000;
  return (utc < endDst || utc >= startDst) ? 660 : 600;
}

void main() {
  test('civil date port matches Dart', () {
    expect(daysFromCivil(1970, 1, 1), 0);
    expect(daysFromCivil(2026, 12, 12), DateTime.utc(2026, 12, 12).millisecondsSinceEpoch ~/ 86400000);
    expect(weekdayIso(daysFromCivil(2026, 12, 12)), 5); // Saturday
  });

  test('EU rule: Kyiv 2026 transitions', () {
    // 29 Mar 2026 01:00 UTC and 25 Oct 2026 01:00 UTC.
    expect(dstActive(utcOf(2026, 3, 29, 0), 120, DstRule.eu), isFalse);
    expect(dstActive(utcOf(2026, 3, 29, 1), 120, DstRule.eu), isTrue);
    expect(dstActive(utcOf(2026, 10, 25, 0), 120, DstRule.eu), isTrue);
    expect(dstActive(utcOf(2026, 10, 25, 1), 120, DstRule.eu), isFalse);
  });

  test('US rule: New York 2026 transitions', () {
    // 8 Mar 2026 07:00 UTC, 1 Nov 2026 06:00 UTC.
    expect(dstActive(utcOf(2026, 3, 8, 6), -300, DstRule.us), isFalse);
    expect(dstActive(utcOf(2026, 3, 8, 7), -300, DstRule.us), isTrue);
    expect(dstActive(utcOf(2026, 11, 1, 5), -300, DstRule.us), isTrue);
    expect(dstActive(utcOf(2026, 11, 1, 6), -300, DstRule.us), isFalse);
  });

  final now = utcOf(2026, 12, 12, 22);

  test('chooseTz picks EU for a Kyiv-like zone', () {
    final c = chooseTz(now, (t) => watchOffsetMin(t, 120, DstRule.eu));
    expect([c.offsetMin, c.rule, c.exact], [120, DstRule.eu, true]);
  });

  test('chooseTz picks US for a New-York-like zone', () {
    final c = chooseTz(now, (t) => watchOffsetMin(t, -300, DstRule.us));
    expect([c.offsetMin, c.rule, c.exact], [-300, DstRule.us, true]);
  });

  test('fixed zones (India +5:30, UTC) need no rule', () {
    expect(chooseTz(now, (_) => 330).rule, DstRule.none);
    expect(chooseTz(now, (_) => 330).exact, isTrue);
    expect(chooseTz(now, (_) => 0).offsetMin, 0);
  });

  test('southern hemisphere falls back to the current offset and asks for re-sync', () {
    final c = chooseTz(now, sydney);
    expect(c.offsetMin, 660); // December = Sydney summer time
    expect(c.rule, DstRule.none);
    expect(c.exact, isFalse);
    final next = nextOffsetChange(now, sydney)!;
    expect(DateTime.fromMillisecondsSinceEpoch(next * 1000, isUtc: true).month, 4);
  });

  test('phone zone of this machine is handled (smoke)', () {
    final c = chooseTz(DateTime.now().millisecondsSinceEpoch ~/ 1000);
    expect(c.offsetMin, inInclusiveRange(-720, 840));
  });
}
