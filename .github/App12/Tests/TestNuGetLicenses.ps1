$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$generator = Join-Path $PSScriptRoot '..\App12\GenerateNuGetLicenses.ps1'
$root = Join-Path ([System.IO.Path]::GetTempPath()) ('wol-nuget-license-test-' + [guid]::NewGuid().ToString('N'))

function Assert-Contains([string]$text, [string]$expected) {
	if (-not $text.Contains($expected)) { throw "Expected generated output to contain: $expected" }
}

try {
	$cache = Join-Path $root 'cache'
	$native = Join-Path $root 'native'
	$output = Join-Path $root 'generated.cs'
	$assetsFile = Join-Path $root 'assets.json'
	$nativeConfig = Join-Path $root 'packages.config'
	New-Item -ItemType Directory -Path $cache, $native | Out-Null

	$libraries = @{}
	$targets = @{}
	foreach ($item in @(
		@{ Id = 'Expression'; Version = '1.0.0'; License = '<license type="expression">MIT</license>' },
		@{ Id = 'File'; Version = '2.0.0'; License = '<license type="file">LICENSE.txt</license>' },
		@{ Id = 'Legacy'; Version = '3.0.0'; License = '<licenseUrl>https://example.org/license</licenseUrl>' },
		@{ Id = 'Missing'; Version = '4.0.0'; License = '' }
	)) {
		$key = "$($item.Id)/$($item.Version)"
		$path = "$($item.Id.ToLowerInvariant())/$($item.Version)"
		$directory = Join-Path $cache $path
		New-Item -ItemType Directory -Path $directory -Force | Out-Null
		$xml = "<package><metadata><id>$($item.Id)</id><version>$($item.Version)</version>$($item.License)</metadata></package>"
		[System.IO.File]::WriteAllText((Join-Path $directory "$($item.Id).nuspec"), $xml)
		$libraries[$key] = @{ type = 'package'; path = $path }
		$targets[$key] = @{ type = 'package' }
	}
	$data = @{ targets = @{ 'net8.0' = $targets; 'net8.0/win-x64' = $targets }; libraries = $libraries; packageFolders = @{ $cache = @{} } }
	[System.IO.File]::WriteAllText($assetsFile, (ConvertTo-Json -InputObject $data -Depth 10))

	$nativeDirectory = Join-Path $native 'Native.5.0.0'
	$zipSource = Join-Path $root 'zip-source'
	New-Item -ItemType Directory -Path $nativeDirectory, $zipSource | Out-Null
	[System.IO.File]::WriteAllText((Join-Path $zipSource 'Native.nuspec'), '<package><metadata><id>Native</id><version>5.0.0</version><license type="file">LICENSE</license></metadata></package>')
	[System.IO.Compression.ZipFile]::CreateFromDirectory($zipSource, (Join-Path $nativeDirectory 'Native.5.0.0.nupkg'))
	[System.IO.File]::WriteAllText($nativeConfig, '<packages><package id="Native" version="5.0.0"/><package id="Expression" version="1.0.0"/></packages>')
	$duplicateDirectory = Join-Path $native 'Expression.1.0.0'
	New-Item -ItemType Directory -Path $duplicateDirectory | Out-Null
	Copy-Item (Join-Path $cache 'expression\1.0.0\Expression.nuspec') $duplicateDirectory

	$warnings = @(& $generator -AssetsFile $assetsFile -TargetFramework 'net8.0' -RuntimeIdentifier 'win-x64' -NativePackagesFile $nativeConfig -NativePackagesDirectory $native -OutputFile $output 3>&1)
	$result = [System.IO.File]::ReadAllText($output)
	Assert-Contains $result '"Expression", "1.0.0", "MIT", "https://licenses.nuget.org/MIT"'
	Assert-Contains $result '"File", "2.0.0", "License file", "https://www.nuget.org/packages/File/2.0.0/license"'
	Assert-Contains $result '"Legacy", "3.0.0", "License", "https://example.org/license"'
	Assert-Contains $result '"Missing", "4.0.0", "License information unavailable", null'
	Assert-Contains $result '"Native", "5.0.0", "License file", "https://www.nuget.org/packages/Native/5.0.0/license"'
	if ([regex]::Matches($result, '"Expression"').Count -ne 1) { throw 'Duplicate package was not removed.' }
	if (-not ($warnings | Where-Object { "$_" -like '*License information unavailable for Missing 4.0.0*' })) { throw 'Missing license warning not emitted.' }

	$lastWrite = [System.IO.File]::GetLastWriteTimeUtc($output)
	& $generator -AssetsFile $assetsFile -TargetFramework 'net8.0' -NativePackagesFile $nativeConfig -NativePackagesDirectory $native -OutputFile $output -WarningAction SilentlyContinue
	if ([System.IO.File]::GetLastWriteTimeUtc($output) -ne $lastWrite) { throw 'Unchanged output was rewritten.' }

	$metadataPath = Join-Path $cache 'expression\1.0.0\Expression.nuspec'
	[System.IO.File]::WriteAllText($metadataPath, '<package><metadata><id>Expression</id><version>1.0.0</version><license type="expression">Apache-2.0</license></metadata></package>')
	& $generator -AssetsFile $assetsFile -TargetFramework 'net8.0' -NativePackagesFile $nativeConfig -NativePackagesDirectory $native -OutputFile $output -WarningAction SilentlyContinue
	Assert-Contains ([System.IO.File]::ReadAllText($output)) '"Expression", "1.0.0", "Apache-2.0", "https://licenses.nuget.org/Apache-2.0"'

	$newDirectory = Join-Path $cache 'file\2.1.0'
	New-Item -ItemType Directory -Path $newDirectory -Force | Out-Null
	[System.IO.File]::WriteAllText((Join-Path $newDirectory 'File.nuspec'), '<package><metadata><id>File</id><version>2.1.0</version><license type="file">LICENSE.txt</license></metadata></package>')
	$targets.Remove('File/2.0.0')
	$targets['File/2.1.0'] = @{ type = 'package' }
	$libraries['File/2.1.0'] = @{ type = 'package'; path = 'file/2.1.0' }
	[System.IO.File]::WriteAllText($assetsFile, (ConvertTo-Json -InputObject $data -Depth 10))
	& $generator -AssetsFile $assetsFile -TargetFramework 'net8.0' -NativePackagesFile $nativeConfig -NativePackagesDirectory $native -OutputFile $output -WarningAction SilentlyContinue
	$result = [System.IO.File]::ReadAllText($output)
	Assert-Contains $result '"File", "2.1.0", "License file", "https://www.nuget.org/packages/File/2.1.0/license"'
	if ($result.Contains('"File", "2.0.0"')) { throw 'Old package version remains in generated output.' }

	$failed = $false
	try { & $generator -AssetsFile $assetsFile -TargetFramework 'missing-target' -NativePackagesFile $nativeConfig -NativePackagesDirectory $native -OutputFile $output } catch { $failed = $true }
	if (-not $failed) { throw 'A missing target must fail the build.' }
	Write-Output 'NuGet license generator tests passed.'
} finally {
	if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
}
