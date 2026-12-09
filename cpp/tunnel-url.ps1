# Prints the public trycloudflare address cloudflared wrote to cf.log, or nothing.
param([string]$Log = "cf.log", [int]$Seconds = 45)
$pattern = 'https://[a-z0-9-]+\.trycloudflare\.com'
for ($i = 0; $i -lt $Seconds; $i++) {
    if (Test-Path $Log) {
        $m = Select-String -Path $Log -Pattern $pattern -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($m) { $m.Matches[0].Value; exit 0 }
    }
    Start-Sleep -Milliseconds 1000
}
exit 1
