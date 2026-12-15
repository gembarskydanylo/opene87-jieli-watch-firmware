import 'package:opene87_watch/app_state.dart';
import 'package:opene87_watch/main.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  testWidgets('demo mode: find, refuse stock E87, connect, change brightness', (t) async {
    final state = AppState.create(demo: true);
    await t.pumpWidget(OpenE87App(state: state));
    expect(find.text('Не підключено'), findsOneWidget);

    await t.tap(find.text('Знайти годинник'));
    await t.pumpAndSettle();
    expect(find.text('OpenE87-337E'), findsOneWidget);
    expect(find.textContaining('Стокова прошивка'), findsOneWidget);

    await t.runAsync(() async {
      await t.tap(find.text('OpenE87-337E'));
      await Future.delayed(const Duration(milliseconds: 200));
    });
    await t.pumpAndSettle();
    expect(find.text('Підключено'), findsWidgets);
    expect(find.textContaining('Заряд 81%'), findsOneWidget);

    await t.tap(find.text('Налаштування'));
    await t.pumpAndSettle();
    expect(find.text('Яскравість: 50%'), findsOneWidget);
  });
}
