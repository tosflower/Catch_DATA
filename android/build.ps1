param(
    [ValidateSet("original","sensor","command","unified")]
    [string]$Role = "original",
    [string]$Jdk = $env:JAVA_HOME,
    [string]$Tools = "$env:ANDROID_HOME\build-tools\35.0.0",
    [string]$Platform = "$env:ANDROID_HOME\platforms\android-35"
)
$ErrorActionPreference = "Stop"
$Root = Split-Path $PSScriptRoot
$Jar = (Resolve-Path "$Platform\android.jar").Path
$Tools = (Resolve-Path $Tools).Path
$Java = (Resolve-Path "$Jdk\bin").Path
$Out = "$Root\build\apk-$([guid]::NewGuid().ToString('N'))"
$Keys = "$env:USERPROFILE\.android\roscar-local"
$Apk = "$Root\Xingtu-Car-1.0.0.apk"
function Invoke-AndroidTool {
    param([string]$Exe)
    & $Exe @args
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed with $LASTEXITCODE" }
}
New-Item -ItemType Directory -Force -Path "$Out\classes","$Out\assets",$Keys | Out-Null
$Manifest = "$PSScriptRoot\AndroidManifest.xml"
$Source = "$PSScriptRoot\MainActivity.java"
$Res = "$PSScriptRoot\res"
if ($Role -eq "original") {
    Copy-Item -LiteralPath "$Root\phone\index.html" -Destination "$Out\assets"
} else {
    $Apk = "$Root\Xingtu-$Role-1.0.0.apk"
    $Source = "$PSScriptRoot\dual\MainActivity.java"
    $Manifest = "$Out\AndroidManifest.xml"
    $Res = "$Out\res"
    Copy-Item -Recurse -LiteralPath "$PSScriptRoot\res" -Destination $Res
    Copy-Item -LiteralPath "$Root\phone\station.html" -Destination "$Out\assets"
    $Xml = [IO.File]::ReadAllText("$PSScriptRoot\AndroidManifest.xml").Replace("com.xiaocheng.roscar","com.xiaocheng.dual.$Role").Replace('android:name=".MainActivity"', 'android:name="com.xiaocheng.dual.MainActivity" android:screenOrientation="portrait"')
    if ($Role -eq "unified") {
        $Apk = "$Root\Xingtu-unified-1.0.1.apk"
        $Xml = $Xml.Replace('android:versionCode="1"','android:versionCode="2"').Replace('android:versionName="1.0.0"','android:versionName="1.0.1"')
        $Xml = $Xml.Replace("星途小车","星途车控").Replace('<application ', '<uses-permission android:name="android.permission.ACCESS_FINE_LOCATION"/><uses-permission android:name="android.permission.ACCESS_COARSE_LOCATION"/><application ')
    } elseif ($Role -eq "sensor") {
        $Xml = $Xml.Replace("星途小车","星途传感器").Replace('<application ', '<uses-permission android:name="android.permission.ACCESS_FINE_LOCATION"/><uses-permission android:name="android.permission.ACCESS_COARSE_LOCATION"/><application ')
        $Icon = "$Res\drawable\icon.xml"
        [IO.File]::WriteAllText($Icon,[IO.File]::ReadAllText($Icon).Replace("#2F6BEA","#087C62"))
    } else {
        $Xml = $Xml.Replace("星途小车","星途指挥台")
    }
    [IO.File]::WriteAllText($Manifest,$Xml)
}
Invoke-AndroidTool "$Tools\aapt2.exe" compile --dir $Res -o "$Out\resources.zip"
Invoke-AndroidTool "$Tools\aapt2.exe" link -I $Jar --manifest $Manifest -A "$Out\assets" -o "$Out\base.apk" "$Out\resources.zip"
Invoke-AndroidTool "$Java\javac.exe" -encoding UTF-8 -source 8 -target 8 -bootclasspath "$Jar;$Tools\core-lambda-stubs.jar" -d "$Out\classes" $Source
Invoke-AndroidTool "$Java\jar.exe" cf "$Out\code.jar" -C "$Out\classes" .
Invoke-AndroidTool "$Java\java.exe" -cp "$Tools\lib\d8.jar" com.android.tools.r8.D8 --lib $Jar --min-api 26 --output $Out "$Out\code.jar"
Invoke-AndroidTool "$Java\jar.exe" uf "$Out\base.apk" -C $Out classes.dex
Invoke-AndroidTool "$Tools\zipalign.exe" -f 4 "$Out\base.apk" "$Out\aligned.apk"
$Store = "$Keys\roscar.p12"
$Pass = "$Keys\password.txt"
if (!(Test-Path $Store)) {
    $Bytes = New-Object byte[] 32
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($Bytes)
    [IO.File]::WriteAllText($Pass,[Convert]::ToBase64String($Bytes))
    Invoke-AndroidTool "$Java\keytool.exe" -genkeypair -keystore $Store -storetype PKCS12 "-storepass:file" $Pass -alias roscar -keyalg RSA -keysize 3072 -validity 10000 -dname "CN=Xingtu ROS Car Local"
}
Invoke-AndroidTool "$Java\java.exe" -jar "$Tools\lib\apksigner.jar" sign --ks $Store --ks-pass "file:$Pass" --out $Apk "$Out\aligned.apk"
Invoke-AndroidTool "$Java\java.exe" -jar "$Tools\lib\apksigner.jar" verify --verbose --print-certs $Apk
Invoke-AndroidTool "$Tools\zipalign.exe" -c 4 $Apk
Invoke-AndroidTool "$Tools\aapt.exe" dump badging $Apk
Get-FileHash $Apk
