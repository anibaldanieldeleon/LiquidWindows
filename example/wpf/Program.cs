// WPF with glass: AllowsTransparency plus a background that is almost, but not quite, clear.
using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using LiquidWindows;

class Program : Window
{
    Program()
    {
        Title = "LiquidWindows in WPF";
        Width = 440; Height = 200; Left = 300; Top = 300;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        AllowsTransparency = true;
        Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0));  // alpha 1, so clicks still land on the window
        var panel = new StackPanel { Margin = new Thickness(24) };
        panel.Children.Add(new TextBlock { Text = "WPF", FontSize = 28, FontWeight = FontWeights.SemiBold, Foreground = Brushes.White });
        panel.Children.Add(new Button { Content = "A real button", Width = 140, Height = 36, Margin = new Thickness(0, 24, 0, 0), HorizontalAlignment = HorizontalAlignment.Left });
        Content = panel;
        MouseLeftButtonDown += (s, e) => DragMove();
        KeyDown += (s, e) => { if (e.Key == Key.Escape) Close(); };
        SourceInitialized += (s, e) =>
        {
            var options = GlassOptions.Default;
            options.CornerRadius = 20;
            new Glass(new WindowInteropHelper(this).Handle, options);
        };
    }

    [STAThread]
    static void Main() { new Application().Run(new Program()); }
}
