# SPDX-License-Identifier: Apache-2.0
#
# Signs Windows files with a code signing certificate that Certum keeps in its cloud
# (SimplySign). Certum offers no interface for a build machine, so this installs Certum's own
# SimplySign Desktop, logs it in with a one-time code computed here, and then signs with
# signtool, which finds the certificate in the user's certificate store while the program is
# logged in.
#
#   simplysign.ps1 install            install SimplySign Desktop (a build machine that is thrown away)
#   simplysign.ps1 login              log in and wait for the certificate
#   simplysign.ps1 sign FILE...       sign the files and check each signature
#   simplysign.ps1 logout             log out and close the program
#
# From the environment, and never printed:
#   CERTUM_USER        the SimplySign account (an e-mail address)
#   CERTUM_OTPAUTH     the otpauth://totp/... line of the QR code shown when the account was made
#   CERTUM_THUMBPRINT  the certificate's SHA-1 fingerprint (not a secret); login and sign refuse any other
#
# A one-time code is good for one login, and a few wrong ones lock the account: never run two
# logins at the same time, and do not start a failed one again and again.
param(
    [Parameter(Mandatory = $true, Position = 0)][ValidateSet('install', 'login', 'sign', 'logout')][string]$Command,
    [Parameter(Position = 1, ValueFromRemainingArguments = $true)][string[]]$Files
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$version = '9.4.3.90'
$installerUrl = "https://files.certum.eu/software/SimplySignDesktop/Windows/$version/SimplySignDesktop-$version-64-bit-en.msi"
$installerSha256 = 'CE2B38EF0124A574BC08E5558726099CAAC79A7C58B8D3D712F629371FE1BCB7'
$program = Join-Path $env:ProgramFiles 'Certum\SimplySign Desktop\SimplySignDesktop.exe'
$timestampUrl = 'http://time.certum.pl'

function Get-Thumbprint {
    $thumbprint = ("$env:CERTUM_THUMBPRINT" -replace '[^0-9A-Fa-f]', '').ToUpperInvariant()
    if ($thumbprint.Length -ne 40) { throw 'CERTUM_THUMBPRINT must be the 40 hexadecimal digits of the certificate''s SHA-1 fingerprint.' }
    $thumbprint
}

function Find-Certificate([string]$Thumbprint) {
    Get-ChildItem Cert:\CurrentUser\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Thumbprint -eq $Thumbprint -and $_.HasPrivateKey } | Select-Object -First 1
}

function Find-Signtool {
    $found = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" -ErrorAction SilentlyContinue |
        Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
    if (-not $found) { throw 'signtool.exe was not found: the Windows SDK is not installed.' }
    $found.FullName
}

# The parts of the otpauth line: the secret (base32), and how codes are made from it.
function Read-Otpauth([string]$Line) {
    $line = $Line.Trim()
    if ($line -notmatch '^otpauth://totp/[^?]*\?(.+)$') { throw 'CERTUM_OTPAUTH is not an otpauth://totp/ line.' }
    $values = @{ algorithm = 'SHA1'; digits = '6'; period = '30' }
    foreach ($pair in $Matches[1].Split('&')) {
        $name, $value = $pair.Split('=', 2)
        $values[$name.ToLowerInvariant()] = [Uri]::UnescapeDataString("$value")
    }
    if (-not $values.ContainsKey('secret')) { throw 'CERTUM_OTPAUTH has no secret.' }
    if ($values.algorithm -notin 'SHA1', 'SHA256', 'SHA512') { throw "CERTUM_OTPAUTH names an algorithm this script does not know." }

    $alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567'
    $bytes = New-Object System.Collections.Generic.List[byte]
    $buffer = 0; $bits = 0
    foreach ($char in $values.secret.ToUpperInvariant().TrimEnd('=').ToCharArray()) {
        $index = $alphabet.IndexOf($char)
        if ($index -lt 0) { throw 'CERTUM_OTPAUTH has a secret that is not base32.' }
        $buffer = ($buffer -shl 5) -bor $index; $bits += 5
        if ($bits -ge 8) { $bits -= 8; $bytes.Add([byte](($buffer -shr $bits) -band 0xff)); $buffer = $buffer -band ((1 -shl $bits) - 1) }
    }
    [pscustomobject]@{ Key = $bytes.ToArray(); Algorithm = $values.algorithm; Digits = [int]$values.digits; Period = [int]$values.period }
}

# The one-time code of a period (RFC 6238).
function Get-Code($Otp, [long]$Counter) {
    $message = [BitConverter]::GetBytes($Counter)
    if ([BitConverter]::IsLittleEndian) { [Array]::Reverse($message) }
    $hmac = New-Object "System.Security.Cryptography.HMAC$($Otp.Algorithm)" -ArgumentList @(, $Otp.Key)
    try { $hash = $hmac.ComputeHash($message) } finally { $hmac.Dispose() }
    $offset = $hash[$hash.Length - 1] -band 0x0f
    # As whole numbers: a byte that is shifted stays a byte.
    $number = (([int]$hash[$offset] -band 0x7f) -shl 24) -bor ([int]$hash[$offset + 1] -shl 16) -bor ([int]$hash[$offset + 2] -shl 8) -bor [int]$hash[$offset + 3]
    ($number % [long][Math]::Pow(10, $Otp.Digits)).ToString().PadLeft($Otp.Digits, '0')
}

switch ($Command) {
    'install' {
        if (-not (Test-Path -LiteralPath $program)) {
            $msi = Join-Path ([IO.Path]::GetTempPath()) "SimplySignDesktop-$version.msi"
            Invoke-WebRequest -Uri $installerUrl -OutFile $msi -TimeoutSec 300 -UseBasicParsing
            # Only the very file this script was written for, and only if Certum's maker signed it.
            $hash = (Get-FileHash -LiteralPath $msi -Algorithm SHA256).Hash
            if ($hash -ne $installerSha256) { throw "The SimplySign installer is not the expected file (SHA-256 $hash)." }
            $signature = Get-AuthenticodeSignature -LiteralPath $msi
            if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'Asseco Data Systems') {
                throw "The SimplySign installer's signature is not Certum's ($($signature.Status))."
            }
            $install = Start-Process msiexec.exe -ArgumentList @('/i', "`"$msi`"", '/quiet', '/norestart', 'ALLUSERS=1', 'REBOOT=ReallySuppress') -PassThru -Wait
            if ($install.ExitCode -notin 0, 3010) { throw "The SimplySign installer failed (msiexec says $($install.ExitCode))." }
            Remove-Item -LiteralPath $msi -Force
        }
        if (-not (Test-Path -LiteralPath $program)) { throw "SimplySign Desktop is not where it should be: $program" }

        # No window may wait for a person: a login that is lost makes signing fail, not hang.
        # The certificate is in the user's store only while the program is logged in.
        $key = 'HKCU:\Software\Certum\SimplySign'
        New-Item -Path $key -Force | Out-Null
        $settings = [ordered]@{
            ShowLoginDialogOnStart = 0; ShowLoginDialogOnAppRequest = 0; RememberLastUserName = 0; Autostart = 0
            UnregisterCertificatesOnDisconnect = 1; RememberPINinCSP = 1; ForgetPINinCSPonDisconnect = 1; LangID = 9
        }
        foreach ($name in $settings.Keys) { New-ItemProperty -Path $key -Name $name -Value $settings[$name] -PropertyType DWord -Force | Out-Null }
        Write-Host "SimplySign Desktop $version is installed."
    }

    'login' {
        $thumbprint = Get-Thumbprint
        $user = "$env:CERTUM_USER".Trim()
        if (-not $user -or -not $env:CERTUM_OTPAUTH) { throw 'CERTUM_USER and CERTUM_OTPAUTH must be set.' }
        $otp = Read-Otpauth $env:CERTUM_OTPAUTH
        if (-not (Test-Path -LiteralPath $program)) { throw 'SimplySign Desktop is not installed: run "install" first.' }

        # Two tries, each with the code of a period of its own, taken early in the period:
        # Certum checks the code some seconds after it was sent, and refuses a period twice.
        $lastPeriod = -1L
        $certificate = $null
        for ($try = 1; $try -le 2 -and -not $certificate; $try++) {
            while ($true) {
                $now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
                $period = [long][Math]::Floor($now / $otp.Period)
                $left = $otp.Period - ($now % $otp.Period)
                if ($period -gt $lastPeriod -and $left -ge 20) { break }
                Start-Sleep -Seconds ($left + 1)
            }
            $lastPeriod = $period
            $code = Get-Code $otp $period
            if ($env:GITHUB_ACTIONS) { Write-Host "::add-mask::$code" }
            Write-Host "Logging in to SimplySign, try $try."
            Start-Process -FilePath $program -ArgumentList @('/autologin', $user, $code) | Out-Null
            $until = (Get-Date).AddSeconds(60)
            do { Start-Sleep -Seconds 2; $certificate = Find-Certificate $thumbprint } while (-not $certificate -and (Get-Date) -lt $until)
        }
        if (-not $certificate) { throw 'The login to SimplySign failed: the certificate did not appear. It is not tried again, since wrong codes lock the account.' }
        Write-Host "Logged in. The certificate is valid until $($certificate.NotAfter.ToString('yyyy-MM-dd'))."
        if ($certificate.NotAfter -lt (Get-Date).AddDays(30) -and $env:GITHUB_ACTIONS) {
            Write-Host "::warning::The Windows code signing certificate ends on $($certificate.NotAfter.ToString('yyyy-MM-dd'))."
        }
    }

    'sign' {
        $thumbprint = Get-Thumbprint
        if (-not $Files) { throw 'sign needs at least one file.' }
        $paths = @($Files | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })
        if (-not (Find-Certificate $thumbprint)) { throw 'The certificate is not there: SimplySign is not logged in.' }
        $signtool = Find-Signtool
        # In batches: a command line has a longest length.
        for ($at = 0; $at -lt $paths.Count; $at += 40) {
            $batch = @($paths[$at..([Math]::Min($at + 39, $paths.Count - 1))])
            & $signtool sign /sha1 $thumbprint /fd SHA256 /tr $timestampUrl /td SHA256 /d kvmux /du https://kvmux.io @batch
            if ($LASTEXITCODE -ne 0) { throw "signtool could not sign (it says $LASTEXITCODE)." }
        }
        foreach ($path in $paths) {
            $signature = Get-AuthenticodeSignature -LiteralPath $path
            if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Thumbprint -ne $thumbprint -or -not $signature.TimeStamperCertificate) {
                throw "The signature of $([IO.Path]::GetFileName($path)) is not as it should be ($($signature.Status))."
            }
        }
        Write-Host "Signed and checked $($paths.Count) file(s)."
    }

    'logout' {
        if (Test-Path -LiteralPath $program) {
            Start-Process -FilePath $program -ArgumentList '/close' -Wait -ErrorAction SilentlyContinue | Out-Null
            Start-Sleep -Seconds 3
        }
        Get-Process SimplySignDesktop -ErrorAction SilentlyContinue | Stop-Process -Force
        Write-Host 'Logged out of SimplySign.'
    }
}
