param(
    [Parameter(Mandatory = $true)]
    [string]$Version,

    [string]$ExePath = "build\Release\StreamPulse.exe",
    [string]$Repo = "poupou-cheater/music-player-poupou"
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$cleanVer = $Version.Trim()
if ($cleanVer.StartsWith("v", [System.StringComparison]::OrdinalIgnoreCase)) {
    $cleanVer = $cleanVer.Substring(1)
}
$tag = "v$cleanVer"

if (-not (Test-Path $ExePath)) {
    Write-Error "Executable introuvable : $ExePath"
    exit 1
}

function Get-GitHubToken {
    if ($env:GITHUB_TOKEN) {
        return $env:GITHUB_TOKEN.Trim()
    }
    if ($env:GH_TOKEN) {
        return $env:GH_TOKEN.Trim()
    }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = "git"
    $psi.Arguments = "credential fill"
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true

    $proc = [System.Diagnostics.Process]::Start($psi)
    $proc.StandardInput.WriteLine("protocol=https")
    $proc.StandardInput.WriteLine("host=github.com")
    $proc.StandardInput.WriteLine("")
    $proc.StandardInput.Close()

    $out = $proc.StandardOutput.ReadToEnd()
    $proc.WaitForExit()

    foreach ($line in ($out -split "`r?`n")) {
        if ($line -match "^password=(.+)$") {
            return $Matches[1].Trim()
        }
    }
    return $null
}

Write-Host "[Git] Verification des changements sur src\library\Models.hpp..."
$diff = git status --porcelain -- "src/library/Models.hpp"
if ($diff) {
    Write-Host "[Git] Commit de la version $cleanVer..."
    git add "src/library/Models.hpp"
    git commit -m "chore: bump version to $tag"
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Echec du commit git."
        exit 1
    }
    git push origin HEAD
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Echec du push git."
        exit 1
    }
}

Write-Host "[Git] Creation / mise a jour du tag $tag..."
git tag -f $tag
if ($LASTEXITCODE -ne 0) {
    Write-Error "Echec de la creation du tag $tag."
    exit 1
}
git push -f origin $tag
if ($LASTEXITCODE -ne 0) {
    Write-Error "Echec du push du tag $tag."
    exit 1
}

$token = Get-GitHubToken
if (-not $token) {
    Write-Error "Impossible de recuperer un token GitHub (definir GITHUB_TOKEN ou se connecter via git credential manager)."
    exit 1
}

$headers = @{
    "Authorization"        = "Bearer $token"
    "Accept"               = "application/vnd.github+json"
    "X-GitHub-Api-Version" = "2022-11-28"
    "User-Agent"           = "StreamPulse-Release-Script"
}

$apiBase = "https://api.github.com/repos/$Repo"
$release = $null

Write-Host "[GitHub] Recherche de la release $tag sur $Repo..."
try {
    $release = Invoke-RestMethod -Uri "$apiBase/releases/tags/$tag" -Headers $headers -Method Get
} catch {
    $status = $null
    if ($_.Exception.Response) {
        $status = [int]$_.Exception.Response.StatusCode
    }
    if ($status -ne 404) {
        throw
    }
}

if ($null -eq $release) {
    Write-Host "[GitHub] Creation de la release $tag (latest)..."
    $body = @{
        tag_name               = $tag
        name                   = "StreamPulse $tag"
        body                   = "Release $tag"
        draft                  = $false
        prerelease             = $false
        generate_release_notes = $true
        make_latest            = "true"
    } | ConvertTo-Json
    $release = Invoke-RestMethod -Uri "$apiBase/releases" -Headers $headers -Method Post -Body $body -ContentType "application/json"
} else {
    Write-Host "[GitHub] Release $tag existante (id=$($release.id)), mise a jour en latest..."
    $body = @{
        name        = "StreamPulse $tag"
        draft       = $false
        prerelease  = $false
        make_latest = "true"
    } | ConvertTo-Json
    $release = Invoke-RestMethod -Uri "$apiBase/releases/$($release.id)" -Headers $headers -Method Patch -Body $body -ContentType "application/json"
}

$assetName = [System.IO.Path]::GetFileName($ExePath)
$existingAssets = Invoke-RestMethod -Uri "$apiBase/releases/$($release.id)/assets" -Headers $headers -Method Get
foreach ($asset in $existingAssets) {
    if ($asset.name -eq $assetName) {
        Write-Host "[GitHub] Suppression de l'ancien asset $assetName (id=$($asset.id))..."
        Invoke-RestMethod -Uri "$apiBase/releases/assets/$($asset.id)" -Headers $headers -Method Delete | Out-Null
    }
}

$uploadUrl = ($release.upload_url -replace "\{\?name,label\}$", "") + "?name=$([System.Uri]::EscapeDataString($assetName))"
$fullExePath = (Resolve-Path $ExePath).Path
$sizeMB = [math]::Round((Get-Item $fullExePath).Length / 1MB, 2)

Write-Host "[GitHub] Upload de $assetName ($sizeMB Mo)..."
$uploadHeaders = @{
    "Authorization"        = "Bearer $token"
    "Accept"               = "application/vnd.github+json"
    "X-GitHub-Api-Version" = "2022-11-28"
    "User-Agent"           = "StreamPulse-Release-Script"
}
$uploaded = Invoke-RestMethod -Uri $uploadUrl -Headers $uploadHeaders -Method Post -InFile $fullExePath -ContentType "application/octet-stream"

Write-Host ""
Write-Host "OK : Release $tag publiee en latest !"
Write-Host "URL   : $($release.html_url)"
Write-Host "Asset : $($uploaded.browser_download_url)"
