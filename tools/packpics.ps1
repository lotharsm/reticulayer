# packpics.ps1: uipictures.txt -> out\uipictures.bin, for reticulayer.rc (build.bat runs it).
# Packs the points of the paths (M, L and C; picredraw.h, Parser::Letters, reads them) and deflates the result: the
# steps between points in letters take half the room that the plain numbers do.
param([string]$in, [string]$out)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Text.RegularExpressions;

public static class PackPics {
    const int One = 66, Base = 87;  // values below One take one letter
    static readonly StringBuilder letters = new StringBuilder();

    static void Letters(StringBuilder o, int v) {
        int z = v < 0 ? -2 * v - 1 : 2 * v;
        if (z < One) { o.Append(letters[z]); return; }
        z -= One;
        if (z < (Base - 1 - One) * Base) { o.Append(letters[One + z / Base]).Append(letters[z % Base]); return; }
        z -= (Base - 1 - One) * Base;
        if (z >= Base * Base * Base) throw new Exception("coordinate too large");
        o.Append(letters[Base - 1]).Append(letters[z / Base / Base]).Append(letters[z / Base % Base]).Append(letters[z % Base]);
    }

    // a path; one with points finer than 1/100 texel stays as it is
    static string Path(string path) {
        string[] t = path.Split(new[] {' '}, StringSplitOptions.RemoveEmptyEntries);
        var o = new StringBuilder();
        char cmd = ' ', last = ' ';
        int x = 0, y = 0, dx = 0, dy = 0;
        for (int i = 0; i < t.Length;) {
            if (t[i].Length == 1 && !char.IsDigit(t[i][0])) {
                cmd = t[i++][0];
                if ("MLC".IndexOf(cmd) < 0) {  // the others, with their numbers, as they are
                    if (o.Length > 0) o.Append(' ');
                    o.Append(cmd);
                    for (; i < t.Length && (t[i].Length > 1 || char.IsDigit(t[i][0])); ++i) o.Append(' ').Append(t[i]);
                    last = ' ';
                    continue;
                }
            }
            if (cmd != last) {
                if (o.Length > 0) o.Append(' ');
                o.Append(char.ToLowerInvariant(cmd));
                dx = dy = 0;
                last = cmd;
            }
            int n = cmd == 'C' ? 6 : 2;
            if ("MLC".IndexOf(cmd) < 0 || i + n > t.Length) throw new Exception("not a path: " + path);
            for (int e = i + n; i < e; i += 2) {
                decimal px = decimal.Parse(t[i], NumberStyles.Float, CultureInfo.InvariantCulture) * 100;
                decimal py = decimal.Parse(t[i + 1], NumberStyles.Float, CultureInfo.InvariantCulture) * 100;
                if (px != decimal.Truncate(px) || py != decimal.Truncate(py)) return path;
                int nx = (int)px - x, ny = (int)py - y;
                Letters(o, cmd == 'C' ? nx - dx : nx);
                Letters(o, cmd == 'C' ? ny - dy : ny);
                x += nx; y += ny; dx = nx; dy = ny;
            }
            if (cmd == 'M') cmd = 'L';
        }
        return o.ToString();
    }

    public static void Run(string from, string to) {
        for (char c = '$'; c < 127; ++c) if (":;?\\".IndexOf(c) < 0) letters.Append(c);
        var o = new StringBuilder();
        var shape = new Regex(@"^( [%+]? *\S:)(.*)$");
        foreach (string line in File.ReadAllLines(from, Encoding.ASCII)) {
            if (line.StartsWith("//")) continue;
            Match m = shape.Match(line);
            o.Append(m.Success ? m.Groups[1].Value + Path(m.Groups[2].Value) : line).Append('\n');
        }
        byte[] b = Encoding.ASCII.GetBytes(o.ToString());
        using (var d = new DeflateStream(File.Create(to), CompressionLevel.Optimal)) d.Write(b, 0, b.Length);
    }
}
'@
[PackPics]::Run((Resolve-Path $in).Path, [IO.Path]::GetFullPath([IO.Path]::Combine((Get-Location).Path, $out)))
