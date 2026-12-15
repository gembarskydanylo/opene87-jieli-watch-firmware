import 'dw_protocol.dart';

/// Port of firmware/core/dw_time.c (civil dates + dw_dst_active) so the app
/// can check that the watch will show exactly the phone's local time.
int daysFromCivil(int y, int m, int d) {
  y -= m <= 2 ? 1 : 0;
  final era = (y >= 0 ? y : y - 399) ~/ 400;
  final yoe = y - era * 400;
  final doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) ~/ 5 + d - 1;
  final doe = yoe * 365 + yoe ~/ 4 - yoe ~/ 100 + doy;
  return era * 146097 + doe - 719468;
}

int weekdayIso(int days) {
  final w = (days + 3) % 7;
  return w < 0 ? w + 7 : w;
}

int _nthWeekday(int y, int m, int wd, int n) {
  if (n > 0) {
    final first = daysFromCivil(y, m, 1);
    final delta = (wd - weekdayIso(first) + 7) % 7;
    return first + delta + 7 * (n - 1);
  }
  final next = m == 12 ? daysFromCivil(y + 1, 1, 1) : daysFromCivil(y, m + 1, 1);
  final last = next - 1;
  return last - (weekdayIso(last) - wd + 7) % 7;
}

bool dstActive(int utc, int offsetMin, DstRule rule) {
  final y = DateTime.fromMillisecondsSinceEpoch(utc * 1000, isUtc: true).year;
  if (rule == DstRule.eu) {
    final start = _nthWeekday(y, 3, 6, 0) * 86400 + 3600;
    final end = _nthWeekday(y, 10, 6, 0) * 86400 + 3600;
    return utc >= start && utc < end;
  }
  if (rule == DstRule.us) {
    final off = offsetMin * 60;
    final start = _nthWeekday(y, 3, 6, 2) * 86400 + 7200 - off;
    final end = _nthWeekday(y, 11, 6, 1) * 86400 + 3600 - off;
    return utc >= start && utc < end;
  }
  return false;
}

/// Offset the watch will apply at [utc] for (offset, rule), in minutes.
int watchOffsetMin(int utc, int offsetMin, DstRule rule) =>
    offsetMin + (dstActive(utc, offsetMin, rule) ? 60 : 0);

class TzChoice {
  final int offsetMin;
  final DstRule rule;

  /// true when the rule reproduces the phone's offsets for the whole year;
  /// false = fallback (current offset, no DST): the app must re-sync after the
  /// next local transition (southern hemisphere, unusual rules).
  final bool exact;
  const TzChoice(this.offsetMin, this.rule, this.exact);
  @override
  String toString() => 'TzChoice($offsetMin, $rule, exact=$exact)';
}

typedef OffsetAt = int Function(int utc); // minutes east of UTC at that instant

int localOffsetAt(int utc) =>
    DateTime.fromMillisecondsSinceEpoch(utc * 1000).timeZoneOffset.inMinutes;

/// Picks the firmware (offset, DST rule) pair that matches the phone's zone.
/// Samples every 3 hours over the year that starts at [nowUtc]
/// (~2 920 checks), so transition instants are verified to ±3 h.
TzChoice chooseTz(int nowUtc, [OffsetAt offsetAt = localOffsetAt]) {
  final current = offsetAt(nowUtc);
  final samples = <int>[];
  for (var t = nowUtc; t < nowUtc + 365 * 86400; t += 3 * 3600) {
    samples.add(t);
  }
  final offsets = {for (final t in samples) t: offsetAt(t)};
  final distinct = offsets.values.toSet();
  if (distinct.length == 1) return TzChoice(current, DstRule.none, true);
  if (distinct.length == 2) {
    final std = distinct.reduce((a, b) => a < b ? a : b);
    final dst = distinct.reduce((a, b) => a > b ? a : b);
    if (dst - std == 60 && std >= -720 && std <= 840) {
      for (final rule in [DstRule.eu, DstRule.us]) {
        if (samples.every((t) => watchOffsetMin(t, std, rule) == offsets[t])) {
          return TzChoice(std, rule, true);
        }
      }
    }
  }
  return TzChoice(current.clamp(-720, 840), DstRule.none, false);
}

/// Next instant after [nowUtc] when the phone's offset changes (for re-sync
/// scheduling when TzChoice.exact is false). null = no change within a year.
int? nextOffsetChange(int nowUtc, [OffsetAt offsetAt = localOffsetAt]) {
  final cur = offsetAt(nowUtc);
  for (var t = nowUtc + 3600; t < nowUtc + 366 * 86400; t += 3600) {
    if (offsetAt(t) != cur) return t;
  }
  return null;
}
