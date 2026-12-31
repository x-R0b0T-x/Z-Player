$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$AppDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$IconDir = Join-Path $AppDir 'icons'
$RcInc   = Join-Path $AppDir 'icons_rc.inc'
$SheetPath = 'D:\TMP\icon_sheet_verify.png'

New-Item -ItemType Directory -Force -Path $IconDir | Out-Null
New-Item -ItemType Directory -Force -Path 'D:\TMP' | Out-Null

function HexColor([string]$hex, [int]$alpha = 255) {
    $h = $hex.TrimStart('#')
    $r = [Convert]::ToInt32($h.Substring(0, 2), 16)
    $g = [Convert]::ToInt32($h.Substring(2, 2), 16)
    $b = [Convert]::ToInt32($h.Substring(4, 2), 16)
    return [System.Drawing.Color]::FromArgb($alpha, $r, $g, $b)
}

function Pt([float]$x, [float]$y) {
    return (New-Object System.Drawing.PointF($x, $y))
}

$Families = @{
    'video-hd'       = @{ Dark = '#0284C7'; Mid = '#38BDF8'; Light = '#BAE6FD'; Text = '#04121D' }
    'video-classic'  = @{ Dark = '#2563EB'; Mid = '#60A5FA'; Light = '#BFDBFE'; Text = '#061329' }
    'video-anim'     = @{ Dark = '#7C3AED'; Mid = '#A78BFA'; Light = '#DDD6FE'; Text = '#130829' }
    'audio-std'      = @{ Dark = '#0891B2'; Mid = '#22D3EE'; Light = '#A5F3FC'; Text = '#041920' }
    'audio-lossless' = @{ Dark = '#B45309'; Mid = '#F59E0B'; Light = '#FDE68A'; Text = '#1F1202' }
    'audio-surround' = @{ Dark = '#E11D48'; Mid = '#FB7185'; Light = '#FECDD3'; Text = '#26050B' }
    'radio-playlist' = @{ Dark = '#0369A1'; Mid = '#7DD3FC'; Light = '#E0F2FE'; Text = '#041624' }
}

$Formats = @(
    # Video (1001..1027)
    @{ Id = 1001; Ext = 'mp4';   Fam = 'video-hd' }
    @{ Id = 1002; Ext = 'm4v';   Fam = 'video-hd' }
    @{ Id = 1003; Ext = 'mkv';   Fam = 'video-hd' }
    @{ Id = 1004; Ext = 'mov';   Fam = 'video-hd' }
    @{ Id = 1005; Ext = 'avi';   Fam = 'video-classic' }
    @{ Id = 1006; Ext = 'webm';  Fam = 'video-hd' }
    @{ Id = 1007; Ext = 'wmv';   Fam = 'video-classic' }
    @{ Id = 1008; Ext = 'asf';   Fam = 'video-classic' }
    @{ Id = 1009; Ext = 'mpg';   Fam = 'video-classic' }
    @{ Id = 1010; Ext = 'mpeg';  Fam = 'video-classic' }
    @{ Id = 1011; Ext = 'm2v';   Fam = 'video-classic' }
    @{ Id = 1012; Ext = 'mts';   Fam = 'video-hd' }
    @{ Id = 1013; Ext = 'm2ts';  Fam = 'video-hd' }
    @{ Id = 1014; Ext = 'ts';    Fam = 'video-hd' }
    @{ Id = 1015; Ext = 'vob';   Fam = 'video-classic' }
    @{ Id = 1016; Ext = '3gp';   Fam = 'video-classic' }
    @{ Id = 1017; Ext = '3g2';   Fam = 'video-classic' }
    @{ Id = 1018; Ext = 'flv';   Fam = 'video-classic' }
    @{ Id = 1019; Ext = 'f4v';   Fam = 'video-classic' }
    @{ Id = 1020; Ext = 'ogv';   Fam = 'video-classic' }
    @{ Id = 1021; Ext = 'rm';    Fam = 'video-classic' }
    @{ Id = 1022; Ext = 'rmvb';  Fam = 'video-classic' }
    @{ Id = 1023; Ext = 'mxf';   Fam = 'video-classic' }
    @{ Id = 1024; Ext = 'dv';    Fam = 'video-classic' }
    @{ Id = 1025; Ext = 'nut';   Fam = 'video-classic' }
    @{ Id = 1026; Ext = 'gif';   Fam = 'video-anim' }
    @{ Id = 1027; Ext = 'apng';  Fam = 'video-anim' }

    # Audio & Radio (1101..1134)
    @{ Id = 1101; Ext = 'mp3';   Fam = 'audio-std' }
    @{ Id = 1102; Ext = 'wav';   Fam = 'audio-lossless' }
    @{ Id = 1103; Ext = 'flac';  Fam = 'audio-lossless' }
    @{ Id = 1104; Ext = 'aac';   Fam = 'audio-std' }
    @{ Id = 1105; Ext = 'm4a';   Fam = 'audio-std' }
    @{ Id = 1106; Ext = 'ogg';   Fam = 'audio-std' }
    @{ Id = 1107; Ext = 'opus';  Fam = 'audio-std' }
    @{ Id = 1108; Ext = 'oga';   Fam = 'audio-std' }
    @{ Id = 1109; Ext = 'wma';   Fam = 'audio-std' }
    @{ Id = 1110; Ext = 'aiff';  Fam = 'audio-lossless' }
    @{ Id = 1111; Ext = 'aif';   Fam = 'audio-lossless' }
    @{ Id = 1112; Ext = 'aifc';  Fam = 'audio-lossless' }
    @{ Id = 1113; Ext = 'ape';   Fam = 'audio-lossless' }
    @{ Id = 1114; Ext = 'wv';    Fam = 'audio-lossless' }
    @{ Id = 1115; Ext = 'tta';   Fam = 'audio-lossless' }
    @{ Id = 1116; Ext = 'ac3';   Fam = 'audio-surround' }
    @{ Id = 1117; Ext = 'eac3';  Fam = 'audio-surround' }
    @{ Id = 1118; Ext = 'dts';   Fam = 'audio-surround' }
    @{ Id = 1119; Ext = 'dtshd'; Fam = 'audio-surround' }
    @{ Id = 1120; Ext = 'thd';   Fam = 'audio-surround' }
    @{ Id = 1121; Ext = 'mka';   Fam = 'audio-surround' }
    @{ Id = 1122; Ext = 'amr';   Fam = 'audio-std' }
    @{ Id = 1123; Ext = 'awb';   Fam = 'audio-std' }
    @{ Id = 1124; Ext = 'mp2';   Fam = 'audio-std' }
    @{ Id = 1125; Ext = 'mp1';   Fam = 'audio-std' }
    @{ Id = 1126; Ext = 'dsf';   Fam = 'audio-lossless' }
    @{ Id = 1127; Ext = 'dff';   Fam = 'audio-lossless' }
    @{ Id = 1128; Ext = 'caf';   Fam = 'audio-lossless' }
    @{ Id = 1129; Ext = 'au';    Fam = 'audio-lossless' }
    @{ Id = 1130; Ext = 'ra';    Fam = 'audio-std' }
    @{ Id = 1131; Ext = 'voc';   Fam = 'audio-std' }
    @{ Id = 1132; Ext = 'm3u';   Fam = 'radio-playlist' }
    @{ Id = 1133; Ext = 'm3u8';  Fam = 'radio-playlist' }
    @{ Id = 1134; Ext = 'pls';   Fam = 'radio-playlist' }
)

function New-FoldSheetPath([float]$S) {
    $gp = New-Object System.Drawing.Drawing2D.GraphicsPath
    $r = 8.0 * $S
    $d = $r * 2.0
    # Top edge -> fold -> right edge -> bottom-right arc -> bottom edge -> bottom-left arc -> left edge -> top-left arc
    $gp.AddLine(24.0 * $S, 8.0 * $S, 78.0 * $S, 8.0 * $S)
    $gp.AddLine(78.0 * $S, 8.0 * $S, 104.0 * $S, 34.0 * $S)
    $gp.AddLine(104.0 * $S, 34.0 * $S, 104.0 * $S, 104.0 * $S)
    $gp.AddArc(88.0 * $S, 96.0 * $S, $d, $d, 0, 90)
    $gp.AddLine(96.0 * $S, 112.0 * $S, 24.0 * $S, 112.0 * $S)
    $gp.AddArc(16.0 * $S, 96.0 * $S, $d, $d, 90, 90)
    $gp.AddLine(16.0 * $S, 104.0 * $S, 16.0 * $S, 16.0 * $S)
    $gp.AddArc(16.0 * $S, 8.0 * $S, $d, $d, 180, 90)
    $gp.CloseFigure()
    return $gp
}

function Draw-RoundRect($g, $brush, [float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $gp = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2.0
    $gp.AddArc($x, $y, $d, $d, 180, 90)
    $gp.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $gp.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $gp.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $gp.CloseFigure()
    if ($brush -is [System.Drawing.Pen]) { $g.DrawPath($brush, $gp) }
    else { $g.FillPath($brush, $gp) }
    $gp.Dispose()
}

function Draw-FamilyMotif($g, [string]$fam, [string]$hexColor, [float]$S) {
    $alpha = 56
    if ($fam -eq 'video-anim') { $alpha = 74 }
    elseif ($fam -eq 'audio-std') { $alpha = 68 }
    elseif ($fam -eq 'audio-lossless') { $alpha = 80 }
    elseif ($fam -eq 'audio-surround' -or $fam -eq 'radio-playlist') { $alpha = 84 }
    $c = HexColor $hexColor $alpha
    $st = $g.Save()
    $g.TranslateTransform(0, 6.0 * $S)

    switch ($fam) {
        'video-hd' {
            $pen = New-Object System.Drawing.Pen($c, (3.2 * $S))
            $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
            $pts = [System.Drawing.PointF[]]@(
                (Pt (48.0 * $S) (36.0 * $S)),
                (Pt (78.0 * $S) (52.0 * $S)),
                (Pt (48.0 * $S) (68.0 * $S))
            )
            $g.DrawPolygon($pen, $pts)
            $pen.Dispose()
        }
        'video-classic' {
            $br = New-Object System.Drawing.SolidBrush($c)
            foreach ($x in @(20.0, 94.0)) {
                foreach ($y in @(24.0, 38.0, 52.0)) {
                    Draw-RoundRect $g $br ($x * $S) ($y * $S) (6.0 * $S) (8.0 * $S) (1.5 * $S)
                }
            }
            $br.Dispose()
        }
        'video-anim' {
            $pen = New-Object System.Drawing.Pen($c, (2.6 * $S))
            Draw-RoundRect $g $pen (26.0 * $S) (24.0 * $S) (46.0 * $S) (32.0 * $S) (5.0 * $S)
            Draw-RoundRect $g $pen (44.0 * $S) (36.0 * $S) (46.0 * $S) (32.0 * $S) (5.0 * $S)
            $pen.Dispose()
        }
        'audio-std' {
            $br = New-Object System.Drawing.SolidBrush($c)
            $bars = @(
                @(28, 48, 22), @(40, 34, 36), @(52, 24, 46),
                @(64, 40, 30), @(76, 28, 42), @(88, 44, 26)
            )
            foreach ($b in $bars) {
                Draw-RoundRect $g $br ($b[0] * $S) ($b[1] * $S) (6.0 * $S) ($b[2] * $S) (3.0 * $S)
            }
            $br.Dispose()
        }
        'audio-lossless' {
            $p1 = New-Object System.Drawing.Pen($c, (2.8 * $S))
            $p2 = New-Object System.Drawing.Pen($c, (1.6 * $S))
            $d1 = [System.Drawing.PointF[]]@(
                (Pt (60.0 * $S) (18.0 * $S)),
                (Pt (90.0 * $S) (48.0 * $S)),
                (Pt (60.0 * $S) (78.0 * $S)),
                (Pt (30.0 * $S) (48.0 * $S))
            )
            $d2 = [System.Drawing.PointF[]]@(
                (Pt (60.0 * $S) (28.0 * $S)),
                (Pt (80.0 * $S) (48.0 * $S)),
                (Pt (60.0 * $S) (68.0 * $S)),
                (Pt (40.0 * $S) (48.0 * $S))
            )
            $g.DrawPolygon($p1, $d1)
            $g.DrawPolygon($p2, $d2)
            $p1.Dispose(); $p2.Dispose()
        }
        'audio-surround' {
            $pen = New-Object System.Drawing.Pen($c, (2.8 * $S))
            $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
            $pen.EndCap   = [System.Drawing.Drawing2D.LineCap]::Round
            $g.DrawArc($pen, (18.0 * $S), (14.0 * $S), (72.0 * $S), (72.0 * $S), 142, 76)
            $g.DrawArc($pen, (30.0 * $S), (14.0 * $S), (72.0 * $S), (72.0 * $S), -38, 76)
            $g.DrawArc($pen, (30.0 * $S), (26.0 * $S), (48.0 * $S), (48.0 * $S), 142, 76)
            $g.DrawArc($pen, (42.0 * $S), (26.0 * $S), (48.0 * $S), (48.0 * $S), -38, 76)
            $pen.Dispose()
        }
        'radio-playlist' {
            $pen = New-Object System.Drawing.Pen($c, (2.8 * $S))
            $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
            $pen.EndCap   = [System.Drawing.Drawing2D.LineCap]::Round
            $g.DrawArc($pen, (32.0 * $S), (44.0 * $S), (56.0 * $S), (56.0 * $S), 218, 104)
            $g.DrawArc($pen, (20.0 * $S), (32.0 * $S), (80.0 * $S), (80.0 * $S), 218, 104)
            $pen.Dispose()
            $br = New-Object System.Drawing.SolidBrush($c)
            $g.FillEllipse($br, (55.5 * $S), (63.5 * $S), (9.0 * $S), (9.0 * $S))
            $br.Dispose()
        }
    }
    $g.Restore($st)
}

function Draw-ZEmblem($g, [float]$S, [float]$tx, [float]$ty, [float]$sc) {
    $st = $g.Save()
    $g.TranslateTransform(($tx * $S), ($ty * $S))
    $g.ScaleTransform($sc, $sc)

    $bTop = New-Object System.Drawing.SolidBrush((HexColor '#E2E8F0'))
    $topPts = [System.Drawing.PointF[]]@(
        (Pt (28.0 * $S) (30.0 * $S)),
        (Pt (92.0 * $S) (30.0 * $S)),
        (Pt (82.0 * $S) (44.0 * $S)),
        (Pt (28.0 * $S) (44.0 * $S))
    )
    $g.FillPolygon($bTop, $topPts)
    $bTop.Dispose()

    $bBot = New-Object System.Drawing.SolidBrush((HexColor '#CBD5E1'))
    $botPts = [System.Drawing.PointF[]]@(
        (Pt (38.0 * $S) (76.0 * $S)),
        (Pt (92.0 * $S) (76.0 * $S)),
        (Pt (92.0 * $S) (90.0 * $S)),
        (Pt (28.0 * $S) (90.0 * $S))
    )
    $g.FillPolygon($bBot, $botPts)
    $bBot.Dispose()

    $pGlow = New-Object System.Drawing.Pen((HexColor '#38BDF8' 90), (2.0 * $S))
    $g.DrawLine($pGlow, (20.0 * $S), (98.0 * $S), (100.0 * $S), (22.0 * $S))
    $pGlow.Dispose()

    $slBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        (Pt (28.0 * $S) (90.0 * $S)),
        (Pt (92.0 * $S) (30.0 * $S)),
        (HexColor '#0284C7'), (HexColor '#BAE6FD')
    )
    $cb = New-Object System.Drawing.Drawing2D.ColorBlend(3)
    $cb.Colors = @((HexColor '#0284C7'), (HexColor '#38BDF8'), (HexColor '#BAE6FD'))
    $cb.Positions = @(0.0, 0.5, 1.0)
    $slBrush.InterpolationColors = $cb
    $slPts = [System.Drawing.PointF[]]@(
        (Pt (92.0 * $S) (30.0 * $S)),
        (Pt (38.0 * $S) (90.0 * $S)),
        (Pt (28.0 * $S) (90.0 * $S)),
        (Pt (82.0 * $S) (30.0 * $S))
    )
    $g.FillPolygon($slBrush, $slPts)
    $slBrush.Dispose()

    $g.Restore($st)
}

function Render-IconBitmap([string]$ext, [hashtable]$fam, [string]$famKey, [int]$outSize) {
    # 4x supersampling (minimum 256px working canvas for crisp text & lines)
    $workSize = [Math]::Max(256, $outSize * 4)
    $bmpHi = New-Object System.Drawing.Bitmap($workSize, $workSize, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmpHi)
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit

    $S = [float]$workSize / 120.0
    $sheetPath = New-FoldSheetPath $S

    # Clip to folded page outline
    $stClip = $g.Save()
    $g.SetClip($sheetPath)

    # Dark obsidian diagonal gradient
    $bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        (Pt (16.0 * $S) (8.0 * $S)),
        (Pt (104.0 * $S) (112.0 * $S)),
        (HexColor '#1E293B'), (HexColor '#090D14')
    )
    $bgBlend = New-Object System.Drawing.Drawing2D.ColorBlend(3)
    $bgBlend.Colors = @((HexColor '#1E293B'), (HexColor '#111827'), (HexColor '#090D14'))
    $bgBlend.Positions = @(0.0, 0.55, 1.0)
    $bgBrush.InterpolationColors = $bgBlend
    $g.FillRectangle($bgBrush, (14.0 * $S), (6.0 * $S), (92.0 * $S), (108.0 * $S))
    $bgBrush.Dispose()

    # Subtle family glow ellipse
    $glowBrush = New-Object System.Drawing.SolidBrush((HexColor $fam.Mid 26))
    $g.FillEllipse($glowBrush, (16.0 * $S), (18.0 * $S), (88.0 * $S), (60.0 * $S))
    $glowBrush.Dispose()

    # Subtle family watermark motif (omit on 16px so small icon stays ultra clean)
    if ($outSize -ge 24) {
        Draw-FamilyMotif $g $famKey $fam.Mid $S
    }

    # Exact Z-Player Obsidian Blade emblem
    if ($outSize -le 16) {
        Draw-ZEmblem $g $S 17.0 14.0 0.72
    } else {
        Draw-ZEmblem $g $S 21.0 14.0 0.65
    }

    # Folded corner accent
    $foldPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $foldPath.AddLine((78.0 * $S), (8.0 * $S), (78.0 * $S), (28.0 * $S))
    $foldPath.AddArc((78.0 * $S), (22.0 * $S), (12.0 * $S), (12.0 * $S), 180, -90)
    $foldPath.AddLine((84.0 * $S), (34.0 * $S), (104.0 * $S), (34.0 * $S))
    $foldPath.CloseFigure()
    $foldBr = New-Object System.Drawing.SolidBrush((HexColor $fam.Mid 235))
    $g.FillPath($foldBr, $foldPath)
    $foldBr.Dispose()
    $foldPath.Dispose()

    $foldPen = New-Object System.Drawing.Pen((HexColor $fam.Light 140), (1.3 * $S))
    $g.DrawLine($foldPen, (78.0 * $S), (8.0 * $S), (78.0 * $S), (34.0 * $S))
    $g.DrawLine($foldPen, (78.0 * $S), (34.0 * $S), (104.0 * $S), (34.0 * $S))
    $foldPen.Dispose()

    # Bottom extension ribbon
    $ribY = if ($outSize -le 16) { 86.0 } else { 82.0 }
    $ribH = 112.0 - $ribY
    $ribBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        (Pt (16.0 * $S) (($ribY + 2.0) * $S)),
        (Pt (104.0 * $S) (112.0 * $S)),
        (HexColor $fam.Dark), (HexColor $fam.Light)
    )
    $ribBlend = New-Object System.Drawing.Drawing2D.ColorBlend(3)
    $ribBlend.Colors = @((HexColor $fam.Dark), (HexColor $fam.Mid), (HexColor $fam.Light))
    $ribBlend.Positions = @(0.0, 0.55, 1.0)
    $ribBrush.InterpolationColors = $ribBlend
    $g.FillRectangle($ribBrush, (16.0 * $S), ($ribY * $S), (88.0 * $S), ($ribH * $S))
    $ribBrush.Dispose()

    $ribLine = New-Object System.Drawing.Pen((HexColor $fam.Light 170), (1.4 * $S))
    $g.DrawLine($ribLine, (16.0 * $S), ($ribY * $S), (104.0 * $S), ($ribY * $S))
    $ribLine.Dispose()

    # Extension label inside ribbon (skip at 16px for crisp readability)
    if ($outSize -ge 24) {
        $lbl = $ext.ToUpperInvariant()
        $basePt = 21.5
        if ($lbl.Length -ge 5) { $basePt = 16.5 }
        elseif ($lbl.Length -eq 4) { $basePt = 18.8 }
        if ($outSize -eq 24) { $basePt += 0.6 }

        $font = New-Object System.Drawing.Font('Consolas', ($basePt * $S), [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
        $sf = New-Object System.Drawing.StringFormat
        $sf.Alignment = [System.Drawing.StringAlignment]::Center
        $sf.LineAlignment = [System.Drawing.StringAlignment]::Center
        $sf.FormatFlags = [System.Drawing.StringFormatFlags]::NoWrap
        $txtBr = New-Object System.Drawing.SolidBrush((HexColor $fam.Text))
        $txtRect = New-Object System.Drawing.RectangleF((16.0 * $S), (($ribY + 1.0) * $S), (88.0 * $S), (($ribH - 1.0) * $S))
        $g.DrawString($lbl, $font, $txtBr, $txtRect, $sf)
        $txtBr.Dispose(); $sf.Dispose(); $font.Dispose()
    }

    $g.Restore($stClip)

    # Outer crisp border
    $borderWidth = if ($outSize -le 16) { 3.2 * $S } else { 2.2 * $S }
    $borderPen = New-Object System.Drawing.Pen((HexColor $fam.Mid 128), $borderWidth)
    $g.DrawPath($borderPen, $sheetPath)
    $borderPen.Dispose()
    $sheetPath.Dispose()
    $g.Dispose()

    # Downsample to exact target size
    $bmpOut = New-Object System.Drawing.Bitmap($outSize, $outSize, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $gd = [System.Drawing.Graphics]::FromImage($bmpOut)
    $gd.Clear([System.Drawing.Color]::Transparent)
    $gd.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $gd.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gd.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $gd.DrawImage($bmpHi, (New-Object System.Drawing.Rectangle(0, 0, $outSize, $outSize)))
    $gd.Dispose()
    $bmpHi.Dispose()
    return $bmpOut
}

function Convert-BitmapToDibBytes([System.Drawing.Bitmap]$bmp) {
    $w = $bmp.Width
    $h = $bmp.Height
    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $stride = $data.Stride
    $raw = New-Object byte[] ($stride * $h)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $raw, 0, $raw.Length)
    $bmp.UnlockBits($data)

    $andStride = [int]([Math]::Ceiling($w / 32.0) * 4)
    $andMask = New-Object byte[] ($andStride * $h)
    $xorSize = $w * $h * 4

    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    # BITMAPINFOHEADER (40 bytes)
    $bw.Write([uint32]40)
    $bw.Write([int32]$w)
    $bw.Write([int32]($h * 2))
    $bw.Write([uint16]1)
    $bw.Write([uint16]32)
    $bw.Write([uint32]0) # BI_RGB
    $bw.Write([uint32]($xorSize + $andMask.Length))
    $bw.Write([int32]0)
    $bw.Write([int32]0)
    $bw.Write([uint32]0)
    $bw.Write([uint32]0)

    # Bottom-up BGRA pixels + AND mask
    for ($y = $h - 1; $y -ge 0; $y--) {
        $rowOff = $y * $stride
        $bw.Write($raw, $rowOff, $w * 4)
        $andRowOff = ($h - 1 - $y) * $andStride
        for ($x = 0; $x -lt $w; $x++) {
            $a = $raw[$rowOff + $x * 4 + 3]
            if ($a -lt 128) {
                $byteIdx = $andRowOff + ($x -shr 3)
                $bitIdx = 7 - ($x -band 7)
                $andMask[$byteIdx] = [byte]($andMask[$byteIdx] -bor (1 -shl $bitIdx))
            }
        }
    }
    $bw.Write($andMask)
    $bw.Flush()
    [byte[]]$bytes = $ms.ToArray()
    $bw.Dispose(); $ms.Dispose()
    return ,$bytes
}

function Convert-BitmapToPngBytes([System.Drawing.Bitmap]$bmp) {
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    [byte[]]$bytes = $ms.ToArray()
    $ms.Dispose()
    return ,$bytes
}

function Write-MultiSizeIco([string]$outPath, [string]$ext, [hashtable]$fam, [string]$famKey) {
    $sizes = @(16, 24, 32, 48, 64, 256)
    $entries = New-Object System.Collections.Generic.List[hashtable]
    foreach ($sz in $sizes) {
        $bmp = Render-IconBitmap $ext $fam $famKey $sz
        [byte[]]$imgBytes = if ($sz -eq 256) {
            Convert-BitmapToPngBytes $bmp
        } else {
            Convert-BitmapToDibBytes $bmp
        }
        $entries.Add(@{ Size = $sz; Bytes = $imgBytes })
        $bmp.Dispose()
    }

    $fs = [System.IO.File]::Create($outPath)
    $bw = New-Object System.IO.BinaryWriter($fs)
    # ICONDIR
    $bw.Write([uint16]0) # reserved
    $bw.Write([uint16]1) # type = ICO
    $bw.Write([uint16]$entries.Count)

    $offset = 6 + (16 * $entries.Count)
    foreach ($e in $entries) {
        [byte[]]$eb = $e.Bytes
        $bDim = if ($e.Size -ge 256) { [byte]0 } else { [byte]$e.Size }
        $bw.Write($bDim)
        $bw.Write($bDim)
        $bw.Write([byte]0) # color count
        $bw.Write([byte]0) # reserved
        $bw.Write([uint16]1) # planes
        $bw.Write([uint16]32) # bit count
        $bw.Write([uint32]$eb.Length)
        $bw.Write([uint32]$offset)
        $offset += $eb.Length
    }
    foreach ($e in $entries) {
        [byte[]]$eb = $e.Bytes
        $bw.Write($eb, 0, $eb.Length)
    }
    $bw.Flush()
    $bw.Dispose()
    $fs.Dispose()
}

$rcLines = New-Object System.Collections.Generic.List[string]
$count = 0
foreach ($f in $Formats) {
    $fam = $Families[$f.Fam]
    $icoFile = Join-Path $IconDir ($f.Ext + '.ico')
    Write-MultiSizeIco $icoFile $f.Ext $fam $f.Fam
    $rcLines.Add("$($f.Id) ICON `"icons/$($f.Ext).ico`"")
    $count++
}

# Write UTF-8 without BOM for rc.exe compatibility
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllLines($RcInc, $rcLines, $utf8NoBom)

# Build contact sheet from sample formats at 64, 32, and 16 px
$samples = @('mp4', 'mkv', 'avi', 'gif', 'mp3', 'flac', 'dts', 'dtshd', 'm3u8')
$sheetW = 9 * 100 + 24
$sheetH = 210
$sheet = New-Object System.Drawing.Bitmap($sheetW, $sheetH, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$gs = [System.Drawing.Graphics]::FromImage($sheet)
$gs.Clear((HexColor '#0D111A'))
$gs.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
$gs.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$lblFont = New-Object System.Drawing.Font('Consolas', 12, [System.Drawing.FontStyle]::Bold)
$lblBr = New-Object System.Drawing.SolidBrush((HexColor '#E2E8F0'))
$subBr = New-Object System.Drawing.SolidBrush((HexColor '#94A3B8'))
$sfC = New-Object System.Drawing.StringFormat
$sfC.Alignment = [System.Drawing.StringAlignment]::Center

for ($i = 0; $i -lt $samples.Count; $i++) {
    $ext = $samples[$i]
    $item = $Formats | Where-Object { $_.Ext -eq $ext } | Select-Object -First 1
    $fam = $Families[$item.Fam]
    $cx = 12 + $i * 100 + 50
    $b64 = Render-IconBitmap $ext $fam $item.Fam 64
    $b32 = Render-IconBitmap $ext $fam $item.Fam 32
    $b16 = Render-IconBitmap $ext $fam $item.Fam 16
    $gs.DrawImage($b64, $cx - 32, 18, 64, 64)
    $gs.DrawImage($b32, $cx - 16, 98, 32, 32)
    $gs.DrawImage($b16, $cx - 8, 144, 16, 16)
    $gs.DrawString(".$ext", $lblFont, $lblBr, [float]$cx, 174.0, $sfC)
    $b64.Dispose(); $b32.Dispose(); $b16.Dispose()
}
$lblFont.Dispose(); $lblBr.Dispose(); $subBr.Dispose(); $sfC.Dispose()
$gs.Dispose()
$sheet.Save($SheetPath, [System.Drawing.Imaging.ImageFormat]::Png)
$sheet.Dispose()

$totalBytes = (Get-ChildItem $IconDir -Filter '*.ico' | Measure-Object -Property Length -Sum).Sum
Write-Output ("Generated=$count icons TotalMB=" + [Math]::Round($totalBytes / 1MB, 2) + " RcInc=$RcInc Sheet=$SheetPath")
