param(
    [Parameter(Mandatory)][string]$Directory,
    [Parameter(Mandatory)][string]$OutputFile
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root = [IO.Path]::GetFullPath($Directory).TrimEnd('\')
$output = [IO.Path]::GetFullPath($OutputFile)
$files = [IO.Directory]::GetFiles($root, '*', [IO.SearchOption]::AllDirectories)
[Array]::Sort($files, [StringComparer]::Ordinal)

$file = [IO.File]::Open($output, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try {
    $zip = [IO.Compression.ZipArchive]::new($file, [IO.Compression.ZipArchiveMode]::Create, $true, [Text.Encoding]::UTF8)
    try {
        foreach ($path in $files) {
            $relative = $path.Substring($root.Length + 1).Replace('\', '/')
            $level = if ($path.EndsWith('.gz', [StringComparison]::OrdinalIgnoreCase)) {
                [IO.Compression.CompressionLevel]::NoCompression
            } else {
                [IO.Compression.CompressionLevel]::Optimal
            }
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $path, $relative, $level)
        }
    } finally {
        $zip.Dispose()
    }
} finally {
    $file.Dispose()
}
