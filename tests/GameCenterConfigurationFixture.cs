using System;
using System.IO;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows.Forms;

// Isolated native UI fixture: never starts a real server or reads MirServer files.
internal static class GameCenterConfigurationFixture
{
    [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr h, int command);
    [STAThread]
    private static void Main(string[] args)
    {
        Application.EnableVisualStyles();
        string modeFile = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "fixture-mode.txt");
        string mode = args.Length > 0 ? args[0] : File.Exists(modeFile) ? File.ReadAllText(modeFile).Trim() : "success";
        if (Path.GetFileNameWithoutExtension(Application.ExecutablePath).Equals("RunGate", StringComparison.OrdinalIgnoreCase)) {
            string serverRoot = Path.GetDirectoryName(AppDomain.CurrentDomain.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar));
            string gatewayMode = File.ReadAllText(Path.Combine(serverRoot, "fixture-mode.txt")).Trim();
            var gateway = new Form { Text = "Gateway fixture", Width = 320, Height = 180 };
            gateway.Shown += delegate {
                if (gatewayMode != "gateway-no-prompt") {
                    var activation = new Form { Text = "\u6e38\u620f\u7f51\u5173", Width = 300, Height = 170 };
                    var input = new TextBox { Left = 12, Top = 42, Width = 250 };
                    var ok = new Button { Text = "\u786e\u5b9a(&O)", Left = 90, Top = 78 };
                    activation.Controls.Add(new Label { Text = "\u8bf7\u8f93\u5165\u7a0b\u5e8f\u6fc0\u6d3b\u7801\uff1a", Left = 12, Top = 18, Width = 250 });
                    activation.Controls.Add(input);
                    activation.Controls.Add(ok);
                    activation.Shown += delegate { File.WriteAllText(Path.Combine(serverRoot, "gateway-prompt.txt"), "ready"); };
                    ok.Click += delegate {
                        File.AppendAllText(Path.Combine(serverRoot, "activation-order.txt"), "gateway" + Environment.NewLine);
                        if (gatewayMode != "gateway-failed" && input.Text == File.ReadAllText(Path.Combine(serverRoot, "accepted-gateway-code.txt")).Trim()) {
                            activation.DialogResult = DialogResult.OK;
                            activation.Close();
                            File.WriteAllText(Path.Combine(serverRoot, "gateway-accepted.txt"), "accepted");
                        }
                    };
                    if (activation.ShowDialog(gateway) != DialogResult.OK) { gateway.Close(); return; }
                }
            };
            Application.Run(gateway);
            return;
        }
        if (Path.GetFileNameWithoutExtension(Application.ExecutablePath).Equals("M2Server", StringComparison.OrdinalIgnoreCase)) {
            string serverRoot = Path.GetDirectoryName(AppDomain.CurrentDomain.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar));
            string engineModeFile = Path.Combine(serverRoot, "fixture-mode.txt");
            string engineMode = File.Exists(engineModeFile) ? File.ReadAllText(engineModeFile).Trim() : "success";
            var engine = new Form { Text = "M2 fixture", Width = 360, Height = 200 };
            var initialization = new TextBox { Multiline = true, Dock = DockStyle.Fill };
            engine.Controls.Add(initialization);
            engine.Shown += delegate {
                ShowWindow(engine.Handle, 4);
                if (engineMode.StartsWith("activation-", StringComparison.Ordinal) ||
                    engineMode == "gateway-first" || engineMode == "gateway-simultaneous" ||
                    engineMode == "gateway-late" || engineMode == "gateway-m2-second") {
                    if (engineMode == "gateway-simultaneous" || engineMode == "gateway-first" || engineMode == "gateway-m2-second") {
                        var waiting = Stopwatch.StartNew();
                        string marker = engineMode == "gateway-first" ? "gateway-accepted.txt" : "gateway-prompt.txt";
                        while (!File.Exists(Path.Combine(serverRoot, marker)) && waiting.ElapsedMilliseconds < 5000) System.Threading.Thread.Sleep(10);
                    }
                    var activation = new Form { Text = engineMode == "activation-unrelated" ? "Other input" : "\u7a0b\u5e8f\u6fc0\u6d3b\u7801", Width = 280, Height = 160 };
                    var input = new TextBox { Left = 12, Top = 20, Width = 235 };
                    var ok = new Button { Text = "OK", Left = 70, Top = 65 };
                    activation.Controls.Add(input);
                    activation.Controls.Add(ok);
                    int attempts = 0;
                    ok.Click += delegate {
                        ++attempts;
                        File.AppendAllText(Path.Combine(serverRoot, "activation-trace.txt"), "attempt:" + attempts + Environment.NewLine);
                        File.AppendAllText(Path.Combine(serverRoot, "activation-order.txt"), "engine" + Environment.NewLine);
                        string acceptedCode = File.ReadAllText(Path.Combine(serverRoot, "accepted-code.txt")).Trim();
                        if (engineMode != "activation-failed" && input.Text == acceptedCode) {
                            activation.DialogResult = DialogResult.OK;
                            activation.Close();
                        }
                    };
                    if (activation.ShowDialog(engine) != DialogResult.OK) { engine.Close(); return; }
                }
                initialization.Text = "\u670d\u52a1\u5668\u521d\u59cb\u5316\u6210\u529f";
                File.WriteAllText(Path.Combine(serverRoot, "engine-ready.txt"), "ready");
            };
            Application.Run(engine);
            return;
        }
        string trace = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "trace.txt");
        Action<string> record = value => File.AppendAllText(trace, value + Environment.NewLine);
        var form = new Form { Text = "BLUE\u6e38\u620f\u63a7\u5236\u53f0 [Fixture]", Width = 600, Height = 400 };
        if (mode == "generic-title") form.Text = "\u670d\u52a1\u5668\u63a7\u5236\u53f0";
        var tabs = new TabControl { Dock = DockStyle.Fill };
        var control = new TabPage("\u670d\u52a1\u7aef\u63a7\u5236");
        var wizard = new TabPage("\u914d\u7f6e\u5411\u5bfc");
        tabs.TabPages.Add(control);
        tabs.TabPages.Add(wizard);
        form.Controls.Add(tabs);
        var serverButton = new Button { Text = "\u542f\u52a8\u6e38\u620f\u670d\u52a1\u5668(&S)", Left = 200, Top = 220, Width = 180 };
        control.Controls.Add(serverButton);
        Process serverProcess = null;
        Process gatewayProcess = null;
        var gatewayTimer = new Timer { Interval = 50 };
        Action startGateway = () => {
            var info = new ProcessStartInfo(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "RunGate\\RunGate.exe"));
            info.UseShellExecute = true;
            info.WindowStyle = ProcessWindowStyle.Hidden;
            gatewayProcess = Process.Start(info);
        };
        gatewayTimer.Tick += delegate {
            if (File.Exists(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "engine-ready.txt"))) {
                gatewayTimer.Stop();
                startGateway();
            }
        };
        form.FormClosing += delegate(object sender, FormClosingEventArgs e) {
            record("exit:requested");
            if (mode == "close-blocked") {
                record("exit:blocked");
                e.Cancel = true;
                return;
            }
            if (serverProcess != null && !serverProcess.HasExited) {
                record("EXIT_BEFORE_STOP");
                e.Cancel = true;
                return;
            }
            if (MessageBox.Show(form, "\u662f\u5426\u786e\u8ba4\u5173\u95ed\u6e38\u620f\u63a7\u5236\u53f0", "Confirm", MessageBoxButtons.YesNo) != DialogResult.Yes) {
                e.Cancel = true;
                return;
            }
            record("exit:confirmed");
        };
        serverButton.Click += delegate {
            if (serverProcess == null || serverProcess.HasExited) {
                record("start");
                if (mode.StartsWith("gateway-", StringComparison.Ordinal) && mode != "gateway-late") startGateway();
                var info = new ProcessStartInfo(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Mir200\\M2Server.exe"));
                info.UseShellExecute = true;
                info.WindowStyle = ProcessWindowStyle.Hidden;
                serverProcess = Process.Start(info);
                if (mode == "gateway-late") gatewayTimer.Start();
                serverButton.Text = "\u505c\u6b62\u6e38\u620f\u670d\u52a1\u5668(&T)";
            } else {
                record("stop");
                serverProcess.CloseMainWindow();
                serverProcess.WaitForExit(3000);
                if (gatewayProcess != null && !gatewayProcess.HasExited) {
                    gatewayProcess.CloseMainWindow();
                    gatewayProcess.WaitForExit(3000);
                }
                serverButton.Text = "\u542f\u52a8\u6e38\u620f\u670d\u52a1\u5668(&S)";
            }
        };
        string[] headings = {
            "\u7b2c\u4e00\u6b65(\u57fa\u672c\u8bbe\u7f6e)",
            "\u7b2c\u4e8c\u6b65(\u767b\u9646\u524d\u7f6e\u670d\u52a1\u5668)",
            "\u7b2c\u4e09\u6b65(\u89d2\u8272\u524d\u7f6e\u670d\u52a1\u5668)",
            "\u7b2c\u56db\u6b65(\u6570\u636e\u5f15\u64ce\u524d\u7f6e\u670d\u52a1\u5668)",
            "\u7b2c\u4e94\u6b65(\u8d26\u53f7\u767b\u5f55\u670d\u52a1\u5668)",
            "\u7b2c\u516d\u6b65(\u6570\u636e\u5e93\u670d\u52a1\u5668)",
            "\u7b2c\u4e03\u6b65(\u6e38\u620f\u65e5\u5fd7\u670d\u52a1\u5668)",
            "\u7b2c\u516b\u6b65(\u53cd\u5916\u6302\u6570\u636e\u5f15\u64ce)",
            "\u7b2c\u4e5d\u6b65(\u4fdd\u5b58\u914d\u7f6e)"
        };
        // Keep every page and its buttons alive, as Delphi TPageControl does.
        // A single mutable heading cannot reproduce races between outgoing/incoming pages.
        var steps = new TabControl { Dock = DockStyle.Fill };
        var pages = new TabPage[9];
        for (int index = 0; index < pages.Length; ++index) {
            pages[index] = new TabPage(headings[index]);
            steps.TabPages.Add(pages[index]);
        }
        wizard.Controls.Add(steps);
        int step = 0;
        bool advancing = false;
        Action<int> selectStep = target => {
            int outgoing = step;
            step = target;
            steps.SelectedIndex = step;
            if (mode == "wrong-step" && step == 3) pages[step].Text = "Unknown step";
            if ((mode == "overlapping-pages" || mode == "persistent-overlap") && outgoing == 1 && step == 2) {
                ShowWindow(pages[outgoing].Handle, 4);
                record("overlap:2,3");
                if (mode == "overlapping-pages") {
                    var overlapTimer = new Timer { Interval = 450 };
                    overlapTimer.Tick += delegate {
                        overlapTimer.Stop(); overlapTimer.Dispose();
                        ShowWindow(pages[outgoing].Handle, 0);
                        record("overlap-ended");
                    };
                    overlapTimer.Start();
                }
            }
        };
        if (mode == "resume") {
            selectStep(8);
            tabs.SelectedIndex = 1;
        }
        for (int index = 0; index < pages.Length; ++index) {
            int pageIndex = index;
            var next = new Button { Text = index < 8 ? "\u4e0b\u4e00\u6b65(&N)" : "\u4fdd\u5b58(&S)", Left = 350, Top = 220, Width = 120 };
            var back = new Button { Text = "\u4e0a\u4e00\u6b65(&P)", Left = 200, Top = 220, Width = 120 };
            pages[index].Controls.Add(next);
            pages[index].Controls.Add(back);
            back.Enabled = index > 0;
            if (mode == "disabled" && index == 2) next.Enabled = false;
            if (mode == "history-text" && index == 2)
                pages[index].Controls.Add(new TextBox { Text = headings[0] + " -> " + headings[1], Left = 10, Top = 20, Width = 450 });
            back.Click += delegate {
                if (pageIndex != step) { record("WRONG_PAGE"); return; }
                record("back:" + step);
                selectStep(Math.Max(0, step - 1));
            };
            next.Click += delegate {
                if (pageIndex != step) { record("WRONG_PAGE"); return; }
                if (step < 8) {
                    record("next:" + (step + 1));
                    if (advancing) { record("DUPLICATE"); return; }
                    advancing = true;
                    var timer = new Timer { Interval = 250 };
                    timer.Tick += delegate {
                        timer.Stop(); timer.Dispose();
                        selectStep(step + 1);
                        advancing = false;
                    };
                    timer.Start();
                    return;
                }
                record("save");
                // 模拟原生保存更新配置时间，验证后续启动不会因此重开已配置的控制台。
                string config = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Config.ini");
                if (File.Exists(config)) File.SetLastWriteTimeUtc(config, DateTime.UtcNow.AddSeconds(1));
                string title = "\u63d0\u793a\u4fe1\u606f";
                if (mode == "save-error") {
                    MessageBox.Show(form, "\u4fdd\u5b58\u5931\u8d25", title, MessageBoxButtons.OK);
                    record("ERROR_ACCEPTED");
                    return;
                }
                MessageBox.Show(form, "\u914d\u7f6e\u5df2\u4fdd\u5b58", title, MessageBoxButtons.OK);
                record("ok:1");
                if (mode == "wrong-dialog") {
                    MessageBox.Show(form, "Unexpected dialog", title, MessageBoxButtons.OK);
                    record("WRONG_ACCEPTED");
                    return;
                }
                if (MessageBox.Show(form, "Apply configuration?", title, MessageBoxButtons.YesNo) != DialogResult.Yes) {
                    record("WRONG_ANSWER"); return;
                }
                record("yes");
                if (mode == "missing-final") return;
                MessageBox.Show(form, "Configuration applied", title, MessageBoxButtons.OK);
                record("ok:3");
                tabs.SelectedIndex = 0;
            };
        }
        form.Shown += delegate {
            var visibleTimer = new Timer { Interval = 100 };
            visibleTimer.Tick += delegate {
                visibleTimer.Stop(); visibleTimer.Dispose();
                ShowWindow(form.Handle, 4); // Show without activating after hidden process startup.
                record("ready");
                if (mode == "blocked") MessageBox.Show(form, "Existing unrelated dialog", "\u63d0\u793a\u4fe1\u606f", MessageBoxButtons.OK);
            };
            visibleTimer.Start();
        };
        Application.Run(form);
    }
}
