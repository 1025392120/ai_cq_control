using System;
using System.IO;
using System.Security.Principal;
using System.Text;

internal static class ServerIdCommandFixture
{
    private static int Main(string[] arguments)
    {
        string directory = AppDomain.CurrentDomain.BaseDirectory;
        string mode = File.ReadAllText(Path.Combine(directory, "mode.txt")).Trim();
        string command = arguments.Length == 1 ? arguments[0] : "invalid";
        bool administrator = new WindowsPrincipal(WindowsIdentity.GetCurrent())
            .IsInRole(WindowsBuiltInRole.Administrator);
        File.AppendAllText(Path.Combine(directory, "trace.log"), command + " admin=" + administrator + "\n");
        if (!administrator) return 20;
        Encoding encoding = mode == "gbk" ? Encoding.GetEncoding(936) : new UTF8Encoding(false);
        string output = "管理员执行返回：" + command + "\r\n";
        if (mode == "stdin-eof") output += "标准输入已关闭：" + (Console.ReadLine() == null) + "\r\n";
        string error = "";
        int exitCode = 0;
        if ((mode == "install-error" && command == "/install") ||
            (mode == "start-error" && command == "/start"))
        {
            error = "模拟指令失败，后续步骤不得执行。\r\n";
            exitCode = 5;
        }
        else if (command == "/state")
        {
            string state = mode == "not-running" ? "NotInstalled" : "Running";
            string text = "前缀：OLRegServer State=" + state + "\r\n附加状态信息。\r\n";
            if (mode == "state-stderr") error = text;
            else output += text;
            exitCode = mode == "state-zero" || mode == "not-running" ? 0 : 4;
        }
        byte[] stdout = encoding.GetBytes(output);
        byte[] stderr = encoding.GetBytes(error);
        Console.OpenStandardOutput().Write(stdout, 0, stdout.Length);
        Console.OpenStandardError().Write(stderr, 0, stderr.Length);
        return exitCode;
    }
}
