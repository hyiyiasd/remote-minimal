param(
    [string]$Server = "$PSScriptRoot\..\bin\Server.exe",
    [string]$QtChecks = "$PSScriptRoot\..\obj\ClientQt-mingw\CoreChecks.exe",
    [string]$AndroidSource = ''
)
$ErrorActionPreference='Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if(!$AndroidSource){
    $AndroidSource = Join-Path $root 'AndroidClient'
    if(!(Test-Path -LiteralPath (Join-Path $AndroidSource 'app\src\main\java\cn\remoteminimal\mobile\Wire.java'))){
        $AndroidSource = Join-Path (Split-Path $root -Parent) 'remote-minimal-android'
    }
}
$AndroidSource = [IO.Path]::GetFullPath($AndroidSource)
if(!(Test-Path -LiteralPath (Join-Path $AndroidSource 'tests\WireIntegration.java'))){throw 'Clone remote-minimal-android beside this repository, or pass -AndroidSource with its path'}
$fixtureRoot=Join-Path $root ('obj\ddns-auth-test\fixture-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixtureRoot -Force | Out-Null
$fixtureFile=Join-Path $fixtureRoot 'payload.bin'
$payload=[byte[]]::new(1048593);[Security.Cryptography.RandomNumberGenerator]::Fill($payload);[IO.File]::WriteAllBytes($fixtureFile,$payload)
$deleteFile=Join-Path $fixtureRoot 'delete-me.txt';[IO.File]::WriteAllText($deleteFile,'owned test fixture')
$key=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\RemoteMinimal\Server')
$originalToken=$key.GetValue('PairingToken',$null)
$jdk=Join-Path $env:USERPROFILE '.jdks\openjdk-26\bin'
$javaClasses=Join-Path $root 'obj\ddns-auth-test\java'
New-Item -ItemType Directory -Path $javaClasses -Force | Out-Null
& (Join-Path $jdk 'javac.exe') -encoding UTF-8 -d $javaClasses "$AndroidSource\app\src\main\java\cn\remoteminimal\mobile\Wire.java" "$AndroidSource\tests\WireIntegration.java"
if($LASTEXITCODE){throw 'Java test compilation failed'}
function Check($condition,[string]$message){if(!$condition){throw $message}}
function Exact($stream,[int]$count){$data=[byte[]]::new($count);$offset=0;while($offset -lt $count){$read=$stream.Read($data,$offset,$count-$offset);if($read -le 0){throw 'Unexpected TLS EOF'};$offset+=$read};return ,$data}
function Request([int]$command,[byte[]]$data,[int]$expected=$command){
    $client=[Net.Sockets.TcpClient]::new($script:address.AddressFamily)
    $stream=$null
    try{
        $client.Connect($script:address,$script:port)
        $stream=[Net.Security.SslStream]::new($client.GetStream(),$false,{param($sender,$cert,$chain,$errors) return $true})
        $stream.ReadTimeout=10000;$stream.WriteTimeout=10000
        $stream.AuthenticateAsClient('localhost',$null,[Security.Authentication.SslProtocols]::Tls12,$false)
        $fingerprint=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream.RemoteCertificate.GetRawCertData())).ToLowerInvariant()
        Check ($fingerprint -eq $script:pin) 'Unexpected fixture certificate'
        $packet=[IO.MemoryStream]::new();$writer=[IO.BinaryWriter]::new($packet)
        $writer.Write([uint16]0xfeff);$writer.Write([uint32]($data.Length+4));$writer.Write([uint16]$command);$writer.Write($data)
        $sum=0;foreach($value in $data){$sum=($sum+[int]$value)-band 65535};$writer.Write([uint16]$sum)
        $bytes=$packet.ToArray();$stream.Write($bytes,0,$bytes.Length);$packet.Dispose()
        $parts=[Collections.Generic.List[byte[]]]::new()
        while($true){
            $header=Exact $stream 8;$length=[BitConverter]::ToUInt32($header,2);$response=[BitConverter]::ToUInt16($header,6)
            Check (([BitConverter]::ToUInt16($header,0)-eq 0xfeff)-and $length -ge 4 -and $length -le 4194324) 'Bad response header'
            $body=Exact $stream ($length-2);$bodyData=[byte[]]::new($length-4);[Array]::Copy($body,$bodyData,$bodyData.Length)
            $sum=0;foreach($value in $bodyData){$sum=($sum+[int]$value)-band 65535};Check ($sum -eq [BitConverter]::ToUInt16($body,$body.Length-2)) 'Bad response checksum'
            if($response -eq 65535){return [pscustomobject]@{Error=[BitConverter]::ToUInt32($bodyData,2);Parts=$parts.ToArray()}}
            if($response -eq 65534){Check ([BitConverter]::ToUInt16($bodyData,0)-eq $expected) 'End command mismatch';return [pscustomobject]@{Error=0;Parts=$parts.ToArray()}}
            Check ($response -eq $expected) 'Response command mismatch';$parts.Add($bodyData)
        }
    }finally{if($stream){$stream.Dispose()};$client.Dispose()}
}
function Authorized([int]$command,[byte[]]$data,[byte[]]$token){return Request 120 ([byte[]]($token+[BitConverter]::GetBytes([uint16]$command)+$data)) $command}
function Read-Startup($process){
    $token=$null;$fingerprint=$null
    while($true){$line=$process.StandardOutput.ReadLine();if($null -eq $line){throw 'Server startup failed'}
        if($line -match '^\[监控\] 配对码 ([0-9A-F]{32})$'){$token=[Convert]::FromHexString($Matches[1])}
        if($line -match '^TLS_CERT ([0-9a-fA-F]{64})$'){$fingerprint=$Matches[1].ToLowerInvariant()}
        if($line -eq 'READY'){Check ($token -and $fingerprint) 'Missing fixture identity';return [pscustomobject]@{Token=$token;Pin=$fingerprint}}
    }
}
function Child([string]$program,[string[]]$arguments,[string]$inputLine){
    $start=[Diagnostics.ProcessStartInfo]::new($program);$start.UseShellExecute=$false;$start.CreateNoWindow=$true
    $start.RedirectStandardInput=$true;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
    foreach($item in $arguments){$start.ArgumentList.Add($item)}
    $process=[Diagnostics.Process]::Start($start);$process.StandardInput.WriteLine($inputLine);$process.StandardInput.Close()
    $outTask=$process.StandardOutput.ReadToEndAsync();$errTask=$process.StandardError.ReadToEndAsync()
    if(!$process.WaitForExit(60000)){$process.Kill($true);throw 'Test child timed out'}
    $output=$outTask.GetAwaiter().GetResult();$errorText=$errTask.GetAwaiter().GetResult()
    if($process.ExitCode){throw "Test child failed: $output $errorText"};return $output
}
try{
    foreach($hostAddress in @('127.0.0.1','::1')){
        $script:address=[Net.IPAddress]::Parse($hostAddress)
        $listener=[Net.Sockets.TcpListener]::new($script:address,0);$listener.Start();$script:port=$listener.LocalEndpoint.Port;$listener.Stop()
        $start=[Diagnostics.ProcessStartInfo]::new([IO.Path]::GetFullPath($Server));$start.UseShellExecute=$false;$start.CreateNoWindow=$true
        $start.RedirectStandardInput=$true;$start.RedirectStandardOutput=$true;$start.ArgumentList.Add([string]$script:port);$start.ArgumentList.Add($hostAddress);$start.ArgumentList.Add('--managed')
        $serverProcess=[Diagnostics.Process]::Start($start)
        try{
            $identity=Read-Startup $serverProcess;$token=$identity.Token;$script:pin=$identity.Pin
            Check ((Request 1981 @()).Error -eq 0) 'Public probe failed'
            foreach($command in @(1,2,3,4,9)){
                $path=if($command -eq 1){''}elseif($command -eq 9){$deleteFile}else{$fixtureFile}
                Check ((Request $command ([Text.Encoding]::UTF8.GetBytes($path))).Error -eq 1326) "Legacy command $command was not denied"
                Check ((Authorized $command ([Text.Encoding]::UTF8.GetBytes($path)) ([byte[]]::new(16))).Error -eq 1326) "Wrong-code command $command was not denied"
            }
            Check (Test-Path -LiteralPath $deleteFile) 'Unauthorized delete had an effect'
            Check ((Request 121 $token).Error -eq 0) 'Valid pairing rejected'
            Check ((Request 121 ([byte[]]::new(16))).Error -eq 1326) 'Invalid pairing accepted'
            Check ((Authorized 1 @() $token).Error -eq 0) 'Authorized drive listing failed'
            $directory=Authorized 2 ([Text.Encoding]::UTF8.GetBytes($fixtureRoot)) $token
            Check ($directory.Error -eq 0 -and $directory.Parts.Count -ge 2) 'Authorized directory listing failed'
            $download=Authorized 4 ([Text.Encoding]::UTF8.GetBytes($fixtureFile)) $token
            Check ($download.Error -eq 0 -and [BitConverter]::ToUInt64($download.Parts[0],0)-eq $payload.Length) 'Download length mismatch'
            $content=[IO.MemoryStream]::new();for($i=1;$i -lt $download.Parts.Count;$i++){$content.Write($download.Parts[$i],0,$download.Parts[$i].Length)}
            Check ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($content.ToArray())) -eq [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($payload))) 'Download integrity mismatch';$content.Dispose()
            $opened=Authorized 3 ([Text.Encoding]::UTF8.GetBytes((Join-Path $fixtureRoot 'missing-file.txt'))) $token
            Check ($opened.Error -ne 1326 -and $opened.Error -ne 0) 'Authenticated open did not reach the file handler'
            Check ((Authorized 9 ([Text.Encoding]::UTF8.GetBytes($deleteFile)) $token).Error -eq 0) 'Authorized delete rejected'
            Check (!(Test-Path -LiteralPath $deleteFile)) 'Authorized delete had no effect'
            [IO.File]::WriteAllText($deleteFile,'owned test fixture')
            Check ((Request 120 $token 120).Error -eq 13) 'Truncated envelope accepted'
            Check ((Request 120 ([byte[]]($token+[BitConverter]::GetBytes([uint16]113))) 120).Error -eq 13) 'Non-file envelope accepted'
            foreach($command in @(113,114)){Check ((Request $command ([byte[]]::new(16))).Error -eq 1326) 'Unauthenticated power request accepted'}
            $javaResult=Child (Join-Path $jdk 'java.exe') @('-cp',$javaClasses,'cn.remoteminimal.mobile.WireIntegration',$hostAddress,[string]$script:port,$script:pin,$fixtureFile) ([Convert]::ToHexString($token))
            Write-Output $javaResult.Trim()
            if(Test-Path -LiteralPath $QtChecks){
                $qtResult=Child ([IO.Path]::GetFullPath($QtChecks)) @($hostAddress,[string]$script:port,$script:pin) ([Convert]::ToHexString($token))
                $hmac=[Security.Cryptography.HMACSHA1]::new([Text.Encoding]::UTF8.GetBytes('secret&'))
                $canonical='A=a%20b%2B~&B=2001%3Adb8%3A%3A1'
                $signed='POST&%2F&'+[Uri]::EscapeDataString($canonical)
                $expected=$canonical+'&Signature='+[Uri]::EscapeDataString([Convert]::ToBase64String($hmac.ComputeHash([Text.Encoding]::UTF8.GetBytes($signed))))
                Check ($qtResult.Contains('SIGNATURE_VECTOR '+$expected)) 'Aliyun RPC signature mismatch';$hmac.Dispose()
                Write-Output (($qtResult -split "`n" | Where-Object {$_ -like 'PASS *'}) -join "`n")
            }else{throw 'Qt CoreChecks executable missing'}
            $serverProcess.StandardInput.WriteLine('refresh');$serverProcess.StandardInput.Flush()
            $line=$serverProcess.StandardOutput.ReadLine();Check ($line -match '([0-9A-F]{32})$') 'Pairing refresh response missing';$newToken=[Convert]::FromHexString($Matches[1])
            Check ((Request 121 $token).Error -eq 1326) 'Old code valid after refresh'
            Check ((Authorized 1 @() $token).Error -eq 1326) 'Old code could list drives after refresh'
            Check ((Request 121 $newToken).Error -eq 0) 'Refreshed code rejected'
            Check ((Authorized 1 @() $newToken).Error -eq 0) 'Refreshed file authorization rejected'
            Write-Output "PASS $hostAddress legacy/wrong/old-code rejection, directory, 1 MiB download, delete, missing-file open and refresh"
        }finally{
            if(!$serverProcess.HasExited){$serverProcess.StandardInput.WriteLine('stop');$serverProcess.StandardInput.Close();if(!$serverProcess.WaitForExit(10000)){$serverProcess.Kill($true)}}
            $serverProcess.Dispose()
            if($null -ne $originalToken){$key.SetValue('PairingToken',$originalToken,[Microsoft.Win32.RegistryValueKind]::Binary)}else{$key.DeleteValue('PairingToken',$false)}
        }
    }
}finally{
    if($null -ne $originalToken){$key.SetValue('PairingToken',$originalToken,[Microsoft.Win32.RegistryValueKind]::Binary)}else{$key.DeleteValue('PairingToken',$false)}
    $key.Dispose()
}
