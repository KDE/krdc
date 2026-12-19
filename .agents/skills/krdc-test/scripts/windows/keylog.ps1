# Runs in tester's session: logs key presses on the input desktop to C:\krdc\keys.txt ("key down H").
Remove-Item C:\krdc\keys.txt -ErrorAction SilentlyContinue
Add-Type -Namespace KrdcTest -Name Keys -MemberDefinition '[DllImport("user32.dll")] public static extern short GetAsyncKeyState(int key);'
$names = @{ 0x08 = 'Back'; 0x09 = 'Tab'; 0x0D = 'Return'; 0x10 = 'Shift'; 0x11 = 'Control'; 0x12 = 'Alt'; 0x1B = 'Escape'; 0x20 = 'Space'; 0x5B = 'LWin'; 0x5C = 'RWin' }
$keys = @(8..0xFE | Where-Object { $_ -lt 0xA0 -or $_ -gt 0xA5 })  # skip left/right duplicates of Shift, Control, Alt
$down = @{}
$out = 'C:\krdc\keys.txt'
foreach ($k in $keys) { [void][KrdcTest.Keys]::GetAsyncKeyState($k) }  # clear "pressed since last call"
Set-Content $out $null  # tells windows_keylog_start that logging has begun
function Log($k, $state) {
    $name = if ($names[$k]) { $names[$k] } elseif ($k -ge 0x30 -and $k -le 0x5A) { [string][char]$k } else { '0x{0:X2}' -f $k }
    Add-Content $out "key $state $name"
}
while ($true) {
    foreach ($k in $keys) {
        $s = [KrdcTest.Keys]::GetAsyncKeyState($k)
        $d = ($s -band 0x8000) -ne 0
        # Bit 0 catches a press that was released again between two polls of this slow loop.
        if (-not $down[$k] -and ($d -or ($s -band 1))) {
            Log $k down
            if (-not $d) { Log $k up }
        } elseif ($down[$k] -and -not $d) {
            Log $k up
        }
        $down[$k] = $d
    }
    Start-Sleep -Milliseconds 5
}
