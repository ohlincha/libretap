// A WCF net.tcp pair of our own for testing Tick on real Windows (the way .NET instrument programs talk).
//   pair.exe server URL SECONDS LOG          answers until SECONDS are over
//   pair.exe client URL CALLS PAUSE_MS LOG   CALLS numbered questions, then ends by itself (exit code 0: all right)
// Question n: "Q" + 6 digits + "|" + bytes (n * 31 + i) & 255; the answer: "A" + the same digits + "|" + those bytes ^ 0x55.
// Sizes: 48 bytes, every 7th 3000 (multiples of 3: .NET then writes them in one piece).  tests/check_wcf.py knows this.
// Build on any Windows with .NET 4: csc /t:winexe /platform:x86|x64 /r:System.ServiceModel.dll pair.cs
using System;
using System.Diagnostics;
using System.IO;
using System.ServiceModel;
using System.ServiceModel.Channels;
using System.Text;
using System.Threading;
using System.Windows.Forms;

[ServiceContract] public interface IAsk { [OperationContract] byte[] Ask(int n, byte[] q); }

[ServiceBehavior(InstanceContextMode = InstanceContextMode.Single, ConcurrencyMode = ConcurrencyMode.Multiple)]
public class Answerer : IAsk
{
    public byte[] Ask(int n, byte[] q)
    {
        byte[] a = (byte[])q.Clone();
        a[0] = (byte)'A';
        for (int i = 8; i < a.Length; i++) a[i] ^= 0x55;
        return a;
    }
}

public static class Pair
{
    static NetTcpBinding Bind()
    {
        NetTcpBinding b = new NetTcpBinding(SecurityMode.None);
        b.HostNameComparisonMode = HostNameComparisonMode.Exact;     // listen on 127.0.0.1 only
        b.MaxReceivedMessageSize = 1 << 20;
        b.ReaderQuotas.MaxArrayLength = 1 << 20;
        return b;
    }

    static byte[] Question(int n)
    {
        byte[] q = new byte[n % 7 == 0 ? 3000 : 48];
        Encoding.ASCII.GetBytes("Q" + n.ToString("000000") + "|").CopyTo(q, 0);
        for (int i = 8; i < q.Length; i++) q[i] = (byte)(n * 31 + i);
        return q;
    }

    static int Client(string url, int calls, int pause, string log)
    {
        int good = 0;
        Stopwatch w = new Stopwatch(), all = Stopwatch.StartNew();
        string err = "-";
        try {
            ChannelFactory<IAsk> f = new ChannelFactory<IAsk>(Bind(), new EndpointAddress(url));
            IAsk c = f.CreateChannel();
            for (int n = 1; n <= calls; n++) {
                byte[] q = Question(n);
                w.Start();
                byte[] a = c.Ask(n, q);
                w.Stop();
                bool same = a.Length == q.Length && a[0] == 'A';
                for (int i = 1; i < q.Length && same; i++) same = a[i] == (i < 8 ? q[i] : (byte)(q[i] ^ 0x55));
                if (same) good++;
                if (pause > 0) Thread.Sleep(pause);
            }
            ((IClientChannel)c).Close();
            f.Close();
        } catch (Exception e) { err = e.GetType().Name + ": " + e.Message.Replace("\r", " ").Replace("\n", " "); }
        File.AppendAllText(log, String.Format("end good={0} calls={1} us_per_call={2} total_ms={3} bits={4} error={5}\r\n",
            good, calls, w.ElapsedTicks * 1000000 / Stopwatch.Frequency / Math.Max(1, calls), all.ElapsedMilliseconds, IntPtr.Size * 8, err));
        return good == calls ? 0 : 1;
    }

    [STAThread]
    public static int Main(string[] a)
    {
        string log = a[a.Length - 1];
        File.AppendAllText(log, "pid " + Process.GetCurrentProcess().Id + "\r\n");
        if (a[0] == "server") {
            using (ServiceHost h = new ServiceHost(new Answerer())) {
                h.AddServiceEndpoint(typeof(IAsk), Bind(), a[1]);
                h.Open();
                File.AppendAllText(log, "open\r\n");
                Thread.Sleep(Math.Min(300, int.Parse(a[2])) * 1000);
                h.Abort();
            }
            return 0;
        }
        int rc = 1;
        Form f = new Form();                    // a window: Tick lists programs by their windows
        f.Text = "Tick test client"; f.Width = 300; f.Height = 120;
        f.StartPosition = FormStartPosition.Manual; f.Left = 20; f.Top = 20;
        Thread t = new Thread(delegate() {
            rc = Client(a[1], int.Parse(a[2]), int.Parse(a[3]), log);
            f.Invoke(new MethodInvoker(f.Close));
        });
        t.IsBackground = true;
        f.Shown += delegate { t.Start(); };
        Application.Run(f);
        return rc;
    }
}
