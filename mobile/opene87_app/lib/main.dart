import 'package:flutter/material.dart';

import 'app_state.dart';
import 'ui/device_page.dart';
import 'ui/media_page.dart';
import 'ui/phone_page.dart';
import 'ui/settings_page.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final demo = await AppState.loadDemoFlag();
  runApp(OpenE87App(state: AppState.create(demo: demo)));
}

class OpenE87App extends StatefulWidget {
  final AppState state;
  const OpenE87App({super.key, required this.state});
  @override
  State<OpenE87App> createState() => _OpenE87AppState();
}

class _OpenE87AppState extends State<OpenE87App> with WidgetsBindingObserver {
  late AppState state = widget.state;
  int tab = 0;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    state.conn.restore();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState s) {
    // Re-sync the clock when the user returns (time zone may have changed).
    if (s == AppLifecycleState.resumed) state.conn.client?.syncTime().ignore();
  }

  Future<void> _toggleDemo(bool v) async {
    await state.conn.forget();
    await AppState.saveDemoFlag(v);
    setState(() => state = AppState.create(demo: v));
    state.conn.restore();
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    // Pages are created inside the builder so every state change rebuilds them.
    Widget page() => switch (tab) {
          0 => DevicePage(state: state, onDemo: _toggleDemo),
          1 => MediaPage(state: state),
          2 => SettingsPage(state: state),
          _ => PhonePage(state: state),
        };
    return MaterialApp(
      title: 'OpenE87',
      theme: ThemeData(colorSchemeSeed: const Color(0xFFFFB000), useMaterial3: true),
      darkTheme: ThemeData(
          colorSchemeSeed: const Color(0xFFFFB000), brightness: Brightness.dark, useMaterial3: true),
      home: ListenableBuilder(
        listenable: state,
        builder: (context, _) => Scaffold(
          appBar: AppBar(title: Text(state.demo ? 'OpenE87 · демо' : 'OpenE87')),
          body: SafeArea(child: page()),
          bottomNavigationBar: NavigationBar(
            selectedIndex: tab,
            onDestinationSelected: (i) => setState(() => tab = i),
            destinations: const [
              NavigationDestination(icon: Icon(Icons.watch), label: 'Годинник'),
              NavigationDestination(icon: Icon(Icons.photo_library), label: 'Медіа'),
              NavigationDestination(icon: Icon(Icons.tune), label: 'Налаштування'),
              NavigationDestination(icon: Icon(Icons.phone_android), label: 'Телефон'),
            ],
          ),
        ),
      ),
    );
  }
}
