<#
    Checks that the Stitcher engine encodes with NVENC: runs the engine once on
    the application's own sample clip (the job its hardware test uses) and
    verifies the result. The engine's exit code alone is not enough: a run that
    delivered no picture also exits with 0. RESULT: PASS therefore needs all of
    this:
      - the shim was loaded during this run and logged a session,
      - a session of the requested codec was opened and initialized successfully,
      - no call the shim made to the driver failed: every status in its log must
        be a success, whether or not the line is indented and whether or not
        data follows it (the shim logs "encode picture:" and "lock bitstream:"
        errors without indentation, prints the returned resource after a
        registration status, and does not count lock errors in its closing
        line),
      - pictures were delivered and the closing count shows none failed,
      - the output file is new and not empty,
      - it decodes completely in software (ffmpeg -hwaccel none), is the
        requested codec and size, and has as many frames as were delivered,
      - that number is what the job's one-second trim of the sample clip leads
        one to expect (within ten percent and one frame).
    The last point needs the frame rate and length of the sample clip, so the
    sample is decoded first. If they cannot be read, the result is FAIL, and in
    a real run the engine is then not started at all.
    Needs the shim in the engine folder; no administrator rights are needed.
    Existing files are never overwritten: the test refuses an -Out whose file
    or side files exist, so nothing from an earlier run can satisfy it.
#>
param(
    [string]$EngineDir = 'C:\Program Files (x86)\Insta360Stitcher\tools\ProStitcher',
    [string]$Sample = '',
    [ValidateSet('h264', 'h265')][string]$Codec = 'h264',
    [int]$Width = 3840,
    [int]$Height = 1920,
    [string]$Settings = '',
    [string]$Out = '',
    [string]$Ffmpeg = '',
    # Only verify the files of an earlier run (-Out and its side files): the
    # engine is not started and the age of the files is not checked. Nothing is
    # written next to those files.
    [switch]$EvaluateOnly
)
$ErrorActionPreference = 'Stop'

$engine = Join-Path $EngineDir 'ProStitcher.exe'
$shim = Join-Path $EngineDir 'nvEncodeAPI64.dll'
if (-not $EvaluateOnly) {
    if (-not (Test-Path -LiteralPath $engine)) { throw "No ProStitcher.exe in '$EngineDir'." }
    if (-not (Test-Path -LiteralPath $shim)) { throw "The shim is not installed in '$EngineDir'. Run Install-Shim.ps1 first." }
}
if (-not $Sample) { $Sample = Join-Path (Split-Path -Parent (Split-Path -Parent $EngineDir)) 'sample\sample.mp4' }
if (-not (Test-Path -LiteralPath $Sample)) { throw "Sample clip not found: $Sample" }
if ($Width -le 0 -or $Height -le 0) { throw 'Width and Height must be positive.' }
if (-not $Ffmpeg) { $Ffmpeg = Join-Path (Split-Path -Parent $EngineDir) 'ffmpeg\ffmpeg.exe' }
if (-not (Test-Path -LiteralPath $Ffmpeg)) {
    throw "ffmpeg.exe not found at '$Ffmpeg'. Pass it with -Ffmpeg: the test verifies the output by decoding it."
}
if (-not $Out) {
    $Out = Join-Path $env:TEMP ('nvenc-shim-selftest-{0}-{1}x{2}-{3}.mp4' -f $Codec, $Width, $Height, (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$jobPath = [IO.Path]::ChangeExtension($Out, '.job.xml')
$console = [IO.Path]::ChangeExtension($Out, '.console.txt')
$engineLog = [IO.Path]::ChangeExtension($Out, '.engine.log')
$shimLog = [IO.Path]::ChangeExtension($Out, '.shim.log')
$codecName = @{ h264 = 'H.264'; h265 = 'HEVC' }[$Codec]
$decoderName = @{ h264 = 'h264'; h265 = 'hevc' }[$Codec]
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

# The decoder's reports go next to the output in a real run (they belong to its
# record) and into a private temporary folder when an earlier run is checked.
$probeDir = ''
if ($EvaluateOnly) {
    $probeDir = Join-Path ([IO.Path]::GetTempPath()) ('nvenc-shim-verify-' + [Guid]::NewGuid().ToString('N'))
    [void](New-Item -ItemType Directory -Path $probeDir)
}
function Get-ProbePath([string]$Tag, [string]$Kind) {
    if ($probeDir) { return (Join-Path $probeDir ('{0}-{1}.txt' -f $Tag, $Kind)) }
    return [IO.Path]::ChangeExtension($Out, ('.verify-{0}.{1}.txt' -f $Tag, $Kind))
}

# Decodes the first video stream of a file in software and reports what ffmpeg saw.
function Invoke-DecodeProbe([string]$Path, [string]$Tag) {
    $progressPath = Get-ProbePath $Tag 'progress'
    $infoPath = Get-ProbePath $Tag 'ffmpeg'
    $arguments = '-hide_banner -nostats -v info -hwaccel none -threads 2 -i "{0}" -map 0:v:0 -f null - -progress pipe:1' -f $Path
    $run = Start-Process -FilePath $Ffmpeg -ArgumentList $arguments -NoNewWindow `
        -RedirectStandardOutput $progressPath -RedirectStandardError $infoPath -PassThru -Wait
    $progress = [IO.File]::ReadAllText($progressPath)
    $info = [IO.File]::ReadAllText($infoPath)
    $probe = @{ ExitCode = $run.ExitCode; Complete = $false; Frames = 0; Codec = ''; Width = 0; Height = 0; Duration = 0.0; Fps = 0.0; Problems = @() }
    if ($progress -match '(?m)^progress=end\s*$') { $probe.Complete = $true }
    $last = [regex]::Matches($progress, '(?m)^frame=(\d+)\s*$') | Select-Object -Last 1
    if ($last) { $probe.Frames = [int]$last.Groups[1].Value }
    $stream = [regex]::Match($info, 'Stream #\d+:\d+(?:\([a-z]+\))?: Video: ([A-Za-z0-9_]+)[^\r\n]*?(\d+)x(\d+) ')
    if ($stream.Success) {
        $probe.Codec = $stream.Groups[1].Value
        $probe.Width = [int]$stream.Groups[2].Value
        $probe.Height = [int]$stream.Groups[3].Value
    }
    $fps = [regex]::Match($info, 'Stream #\d+:\d+(?:\([a-z]+\))?: Video: [^\r\n]*?([\d.]+) fps')
    if ($fps.Success) { $probe.Fps = [double]::Parse($fps.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) }
    $duration = [regex]::Match($info, 'Duration: (\d+):(\d\d):(\d\d(?:\.\d+)?)')
    if ($duration.Success) {
        $probe.Duration = [int]$duration.Groups[1].Value * 3600 + [int]$duration.Groups[2].Value * 60 +
            [double]::Parse($duration.Groups[3].Value, [Globalization.CultureInfo]::InvariantCulture)
    }
    # At info level ffmpeg says nothing about a clean file; anything of this kind means it is not clean.
    $probe.Problems = @([IO.File]::ReadAllLines($infoPath) | Where-Object {
        $_ -match '(?i)\berror\b|corrupt|conceal|unable to|could not|non-?monoton|invalid (data|nal)|partial file|no frame'
    } | ForEach-Object { $_.Trim() })
    return $probe
}

# What the job lets one expect. It stitches a fixed part of the sample clip
# (its trim, one second), so about trim x frame rate frames, or all of a shorter
# clip. Ten percent and one frame either way, because the engine's rule for the
# frame at the trim boundary is not established. The sample clip must decode
# cleanly to its end for that; otherwise nothing can be expected, and the test
# cannot pass.
function Get-Expectation {
    $clip = Invoke-DecodeProbe $Sample 'sample'
    if ($clip.ExitCode -ne 0) { return @{ Clip = $clip; Problem = "decoding the sample clip failed (ffmpeg exit code $($clip.ExitCode))" } }
    if ($clip.Problems.Count) { return @{ Clip = $clip; Problem = "ffmpeg complained about the sample clip: $($clip.Problems[0])" } }
    if (-not $clip.Complete) { return @{ Clip = $clip; Problem = 'the sample clip did not decode to its end' } }
    if ($clip.Duration -le 0 -or $clip.Fps -le 0) { return @{ Clip = $clip; Problem = 'the frame rate or length of the sample clip could not be read' } }
    $template = [IO.File]::ReadAllText((Join-Path $here 'selftest\hardware-encode-selftest.xml'))
    $trim = [regex]::Match($template, '<trim start="([\d.]+)" end="([\d.]+)"/>')
    if (-not $trim.Success) { return @{ Clip = $clip; Problem = 'the trim of the job template could not be read' } }
    $from = [double]::Parse($trim.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
    $to = [double]::Parse($trim.Groups[2].Value, [Globalization.CultureInfo]::InvariantCulture)
    if ($to -le $from) { return @{ Clip = $clip; Problem = 'the trim of the job template is empty' } }
    $seconds = [Math]::Min($to - $from, $clip.Duration)
    $expected = $seconds * $clip.Fps
    return @{
        Clip = $clip; Problem = ''; Expected = $expected
        Low = [int][Math]::Floor($expected * 0.9 - 1)
        High = [int][Math]::Ceiling($expected * 1.1 + 1)
        Text = ('Sample clip: {0} frame(s) in {1:N2} s at {2:N2} frames/s; the job stitches {3:N2} s of it, about {4:N1} frame(s)' -f `
            $clip.Frames, $clip.Duration, $clip.Fps, $seconds, $expected)
    }
}

try {
    if (-not $EvaluateOnly) {
        foreach ($path in @($Out, $jobPath, $console, "$console.err.txt", $engineLog, $shimLog,
                (Get-ProbePath 'sample' 'progress'), (Get-ProbePath 'sample' 'ffmpeg'),
                (Get-ProbePath 'output' 'progress'), (Get-ProbePath 'output' 'ffmpeg'))) {
            if (Test-Path -LiteralPath $path) {
                throw "'$path' exists already. Choose another -Out: the test writes only new files, so an old file can never pass for a new one."
            }
        }
    }

    # ---- the sample clip first: without its frame rate and length a stitch could not be judged
    $expectation = Get-Expectation
    if ($expectation.Problem) {
        if (-not $EvaluateOnly) {
            Write-Host 'RESULT: FAIL'
            Write-Host ('  - {0}: without the frame rate and length of the sample clip the result could not be judged, so the engine was not started' -f $expectation.Problem)
            exit 1
        }
        Write-Host ('The sample clip cannot be checked: {0}' -f $expectation.Problem)
    } else {
        Write-Host $expectation.Text
    }

    $reasons = New-Object System.Collections.Generic.List[string]
    $process = $null
    $start = [DateTime]::UtcNow
    if (-not $EvaluateOnly) {
        $template = Join-Path $here 'selftest\hardware-encode-selftest.xml'
        $job = [IO.File]::ReadAllText($template)
        $job = $job.Replace('{SAMPLE}', [System.Security.SecurityElement]::Escape($Sample))
        # "$$" stands for a literal dollar sign in a regular-expression replacement.
        $destination = 'dst="' + $Out.Replace('\', '/').Replace('$', '$$') + '"'
        $job = [regex]::Replace($job, 'dst="[^"]*"', $destination)
        $job = [regex]::Replace($job, '<video fps="30" codec="[^"]*"', ('<video fps="30" codec="{0}"' -f $Codec))
        $job = [regex]::Replace($job, '<output width="\d+" height="\d+"', ('<output width="{0}" height="{1}"' -f $Width, $Height))
        [IO.File]::WriteAllText($jobPath, $job, (New-Object Text.UTF8Encoding($false)))

        # The shim reads its log and settings path from the environment of the engine.
        $env:NVENC_SHIM_LOG = $shimLog
        if ($Settings) {
            $env:NVENC_SHIM_INI = (Resolve-Path -LiteralPath $Settings).Path
        } else {
            Remove-Item Env:NVENC_SHIM_INI -ErrorAction SilentlyContinue
        }
        Remove-Item Env:NVENC_SHIM_TRACE -ErrorAction SilentlyContinue
        $start = [DateTime]::UtcNow
        try {
            # The engine loads its components from its own folder, so that is the working directory.
            $arguments = '-w stitch -n 8 -x "{0}" -l "{1}"' -f $jobPath, $engineLog
            $process = Start-Process -FilePath $engine -ArgumentList $arguments -WorkingDirectory $EngineDir `
                -RedirectStandardOutput $console -RedirectStandardError ($console + '.err.txt') -PassThru -Wait
        } finally {
            Remove-Item Env:NVENC_SHIM_LOG, Env:NVENC_SHIM_INI -ErrorAction SilentlyContinue
        }
        Write-Host ('Engine exit code: {0}' -f $process.ExitCode)
        if ($process.ExitCode -ne 0) { $reasons.Add("the engine exited with code $($process.ExitCode)") }
    }

    # ---- what the shim recorded during this run
    $delivered = 0
    if (-not (Test-Path -LiteralPath $shimLog)) {
        $reasons.Add('the shim wrote no log: the engine did not load it')
    } else {
        $lines = [IO.File]::ReadAllLines($shimLog)
        foreach ($line in $lines) {
            if ($line -match 'preset requested|initialize|lookahead|replaced|rate control|-> |encoder closed|driver|unchanged|forwarded|encode picture|lock bitstream|register|map|buffer|refused|explanation') {
                Write-Host ('  ' + $line)
            }
        }
        $body = @($lines | ForEach-Object { $_ -replace '^\[[^\]]*\] ', '' })
        if (-not @($body | Where-Object { $_ -match '^create instance: client function table' }).Count) {
            $reasons.Add('no program created an encoder instance through the shim')
        }
        if (@($body | Where-Object { $_ -match 'passed through unchanged|left as the driver filled it' }).Count) {
            $reasons.Add('the shim adapted nothing on this driver: the encoder calls went to the driver unchanged')
        }
        if (@($body | Where-Object { $_ -match 'nothing is forwarded' }).Count) {
            $reasons.Add("the shim could not load the driver's library or an entry point of it: it forwarded nothing")
        }
        if (-not @($body | Where-Object { $_ -match '^open session: client API [\d.]+, \w+ device: 0 SUCCESS$' }).Count) {
            $reasons.Add('no encoder session was opened successfully')
        }
        $initialized = $false
        for ($i = 0; $i -lt $body.Length; $i++) {
            if ($body[$i] -ceq "initialize $codecName encoder") {
                $answer = $null
                for ($j = $i + 1; $j -lt $body.Length -and $null -eq $answer; $j++) {
                    if ($body[$j] -match '^\s+-> (-?\d+) ') { $answer = $Matches[1] }
                }
                if ($answer -eq '0') { $initialized = $true } else { $reasons.Add("initializing the $codecName encoder failed (status $answer)") }
            }
        }
        if (-not $initialized) { $reasons.Add("no $codecName encoder was initialized") }

        # Every call the shim reports carries "<number> <NAME>" after ": " or "-> ".
        # Indentation is decoration: the errors of the engine's own calls are
        # logged without it. Defined data may follow the status (the returned
        # resource after a registration, the byte count after a lock), so the
        # status is read wherever it stands in its line, and every status of a
        # line is read. "encode picture:" and "lock bitstream:" lines exist only
        # for errors; lock errors are not in the closing line's "failed" count.
        # The closing line itself has numbers after a colon that are no status.
        $statusPattern = '(?:: |-> )(-?\d+) ([A-Za-z][A-Za-z_0-9]*)(?=[\s,;]|$)'
        $failedCalls = New-Object System.Collections.Generic.List[string]
        foreach ($line in $body) {
            $text = $line.Trim()
            if ($text -match '^(H\.264|HEVC|unknown) encoder closed') { continue }
            $failed = $text -match '^(encode picture|lock bitstream): '
            if (-not $failed) {
                foreach ($status in [regex]::Matches($text, $statusPattern)) {
                    $number = $status.Groups[1].Value
                    $name = $status.Groups[2].Value
                    if ($number -eq '0' -and $name -ceq 'SUCCESS') { continue }
                    # A picture the encoder holds back is its normal answer while the pipeline fills; only the trace notes it.
                    if ($name -ceq 'NEED_MORE_INPUT' -and $text -match '^(picture \d+:|bitstream lock \(wait \d+\): )') { continue }
                    $failed = $true
                }
            }
            if ($failed) { $failedCalls.Add($text) }
        }
        if ($failedCalls.Count) {
            $lockErrors = @($failedCalls | Where-Object { $_ -match '^lock bitstream:' }).Count
            $pictureErrors = @($failedCalls | Where-Object { $_ -match '^encode picture:' }).Count
            $reasons.Add("$($failedCalls.Count) failed encoder or driver call(s) ($pictureErrors encode picture, $lockErrors lock bitstream), for example '$($failedCalls[0])'")
        }
        $summary = $null
        for ($i = $body.Length - 1; $i -ge 0 -and $null -eq $summary; $i--) {
            $found = [regex]::Match($body[$i], '^(H\.264|HEVC) encoder closed \(preset [^)]*\): (\d+) pictures accepted, (\d+) delivered, (\d+) held back, (\d+) failed; (\d+) bytes;')
            if ($found.Success) { $summary = $found }
        }
        if ($null -eq $summary) {
            $reasons.Add('no encoder session was closed: nothing was encoded through the shim')
        } else {
            $delivered = [int]$summary.Groups[3].Value
            if ($summary.Groups[1].Value -cne $codecName) { $reasons.Add("the session encoded $($summary.Groups[1].Value), not $codecName") }
            if ([int]$summary.Groups[5].Value -ne 0) { $reasons.Add("$($summary.Groups[5].Value) picture(s) failed") }
            if ($delivered -lt 1) { $reasons.Add('the encoder delivered no picture') }
            if ([long]$summary.Groups[6].Value -lt 1) { $reasons.Add('the encoder delivered no data') }
        }
    }

    # ---- the output file
    if (-not (Test-Path -LiteralPath $Out)) {
        $reasons.Add('the engine wrote no output file')
    } else {
        $file = Get-Item -LiteralPath $Out
        Write-Host ('Output: {0} ({1:N0} bytes)' -f $Out, $file.Length)
        if ($file.Length -le 0) { $reasons.Add('the output file is empty') }
        if (-not $EvaluateOnly -and $file.LastWriteTimeUtc -lt $start.AddSeconds(-2)) { $reasons.Add('the output file is older than this run') }
    }

    # ---- the output decoded in software, and the number of frames to expect
    if (Test-Path -LiteralPath $Out) {
        $output = Invoke-DecodeProbe $Out 'output'
        if ($output.ExitCode -ne 0) { $reasons.Add("decoding the output failed (ffmpeg exit code $($output.ExitCode))") }
        if ($output.Problems.Count) { $reasons.Add("ffmpeg complained about the output: $($output.Problems[0])") }
        if (-not $output.Complete) { $reasons.Add('the output did not decode to its end') }
        if ($output.Codec -cne $decoderName) { $reasons.Add("the output is $($output.Codec), not $decoderName") }
        if ($output.Width -ne $Width -or $output.Height -ne $Height) {
            $reasons.Add("the output is $($output.Width)x$($output.Height), not ${Width}x${Height}")
        }
        if ($output.Frames -ne $delivered) { $reasons.Add("the output has $($output.Frames) frame(s), the encoder delivered $delivered") }
        Write-Host ('Decoded: {0} {1}x{2}, {3} frame(s), {4:N2} s, in software' -f $output.Codec, $output.Width, $output.Height, $output.Frames, $output.Duration)
    }
    if ($expectation.Problem) {
        $reasons.Add("$($expectation.Problem); so the number of frames could not be compared with the job")
    } elseif ($delivered -lt $expectation.Low -or $delivered -gt $expectation.High) {
        $reasons.Add("about $([int]$expectation.Expected) frame(s) were to be stitched, the encoder delivered $delivered")
    }

    if (-not $EvaluateOnly) { Write-Host ('Shim log: {0}' -f $shimLog) }
    if ($reasons.Count -eq 0) {
        Write-Host 'RESULT: PASS'
        exit 0
    }
    Write-Host 'RESULT: FAIL'
    foreach ($reason in $reasons) { Write-Host ('  - ' + $reason) }
    if (-not $EvaluateOnly) { Write-Host "(details: $console)" }
    exit 1
} finally {
    if ($probeDir -and (Test-Path -LiteralPath $probeDir)) { Remove-Item -LiteralPath $probeDir -Recurse -Force }
}
