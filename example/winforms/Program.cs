// WinForms with glass: everything painted in TransparencyKey becomes a hole, and the glass shows through it.
using System;
using System.Drawing;
using System.Windows.Forms;
using LiquidWindows;

class Program : Form
{
    Program()
    {
        Text = "LiquidWindows in WinForms";
        StartPosition = FormStartPosition.Manual;
        Location = new Point(300, 300);
        ClientSize = new Size(440, 200);
        FormBorderStyle = FormBorderStyle.None;
        BackColor = TransparencyKey = Color.FromArgb(20, 21, 22);  // dark, so the edges of the text stay clean
        Controls.Add(new Label { Text = "WinForms", Font = new Font("Segoe UI Semibold", 21), ForeColor = Color.White, AutoSize = true, Location = new Point(20, 20) });
        Controls.Add(new Button { Text = "A real button", BackColor = Color.White, Bounds = new Rectangle(24, 88, 140, 36) });
        KeyPreview = true;
        KeyDown += (s, e) => { if (e.KeyCode == Keys.Escape) Close(); };
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        var options = GlassOptions.Default;
        options.CornerRadius = 20;
        new Glass(Handle, options);
    }

    [STAThread]
    static void Main() { Application.EnableVisualStyles(); Application.Run(new Program()); }
}
