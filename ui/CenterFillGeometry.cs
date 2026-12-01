using System;
using System.Globalization;
using System.Windows;
using System.Windows.Data;
using System.Windows.Media;

namespace AudioBalanceLock;

public sealed class CenterFillGeometry : IMultiValueConverter
{
    public object Convert(object[] values, Type targetType, object parameter, CultureInfo culture)
    {
        if (values is not [double width, double minimum, double maximum, double value, bool reversed]
            || width <= 0 || maximum <= minimum)
            return Geometry.Empty;

        double center = width / 2;
        double thumb = width * (value - minimum) / (maximum - minimum);
        if (reversed) thumb = width - thumb;
        if (thumb == center) return Geometry.Empty;

        var fill = new Rect(Math.Min(center, thumb), 0, Math.Abs(center - thumb), 4);
        return new RectangleGeometry(fill, 2, 2);
    }

    public object[] ConvertBack(object value, Type[] targetTypes, object parameter, CultureInfo culture)
        => throw new NotSupportedException();
}
