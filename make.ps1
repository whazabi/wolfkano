param(
    [Parameter(Position=0)]
    [string]$Target = "all",
    
    [string]$Config = "Debug",
    
    [string]$Generator = "auto"  # auto, vs, ninja, nmake
)

# Build directory
$BUILD_DIR = "build"

function Test-VSBuildTools {
    Write-Host "Checking for Visual Studio Build Tools..." -ForegroundColor Yellow
    
    $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vsWhere) {
        $installPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($installPath) {
            Write-Host "✓ Visual Studio Build Tools found at: $installPath" -ForegroundColor Green
            $buildToolsPath = $installPath
            return $buildToolsPath
        }
    }
    
    # Also check for standalone Build Tools installation
    $buildToolsPath = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools"
    if (Test-Path $buildToolsPath) {
        Write-Host "✓ Visual Studio Build Tools 2022 found at: $buildToolsPath" -ForegroundColor Green
        return $buildToolsPath
    }

    $buildToolsPath = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\18\BuildTools"
    if (Test-Path $buildToolsPath) {
        Write-Host "✓ Visual Studio Build Tools 2026 found at: $buildToolsPath" -ForegroundColor Green
        return $buildToolsPath
    }
    
    Write-Host "✗ Visual Studio Build Tools not found" -ForegroundColor Red
    return $false
}

function Find-VcpkgInstallation {
    Write-Host "Searching for vcpkg installation..." -ForegroundColor Yellow
    $buildToolsPath = Test-VSBuildTools
    if ($buildToolsPath){
        $vcpkgPath = Join-Path $buildToolsPath "VC\vcpkg"
        if (Test-Path $vcpkgPath) {
            Write-Host "✓ Found vcpkg at: $vcpkgPath" -ForegroundColor Green
            return $vcpkgPath
        }
    }
    
    # Common vcpkg installation locations
    $commonPaths = @(
        "${env:VCPKG_ROOT}",
        "${env:ProgramFiles}\vcpkg",
        "${env:ProgramFiles(x86)}\vcpkg", 
        "C:\vcpkg",
        "C:\tools\vcpkg",
        "${env:USERPROFILE}\vcpkg",
        "${env:USERPROFILE}\.vcpkg",
        "${env:LOCALAPPDATA}\vcpkg"
    )
    
    foreach ($path in $commonPaths) {
        if ($path -and (Test-Path $path)) {
            $vcpkgExe = Join-Path $path "vcpkg.exe"
            if (Test-Path $vcpkgExe) {
                Write-Host "✓ Found vcpkg at: $path" -ForegroundColor Green
                return $path
            }
        }
    }
    
    # Try to find vcpkg in PATH
    try {
        $vcpkgCmd = Get-Command vcpkg -ErrorAction Stop
        $vcpkgPath = Split-Path $vcpkgCmd.Source -Parent
        Write-Host "✓ Found vcpkg in PATH at: $vcpkgPath" -ForegroundColor Green
        return $vcpkgPath
    } catch {
        # vcpkg not in PATH
    }
    
    Write-Host "✗ vcpkg not found in common locations" -ForegroundColor Red
    return $null
}

function Initialize-GitEnvironment {
    $gitCandidates = @(
        (Get-Command git -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
        "C:\Program Files\Git\cmd\git.exe",
        "C:\Program Files\Git\bin\git.exe",
        "C:\Program Files (x86)\Git\cmd\git.exe",
        "C:\Program Files (x86)\Git\bin\git.exe"
    ) | Where-Object { $_ -and (Test-Path $_) } | Select-Object -Unique

    if ($gitCandidates.Count -gt 0) {
        $gitPath = $gitCandidates[0]
        $gitDir = Split-Path $gitPath -Parent
        if (-not ($env:PATH -split ';' | Where-Object { $_ -eq $gitDir })) {
            $env:PATH = "$gitDir;$env:PATH"
        }
        $env:GIT = $gitPath
        $env:VCPKG_FORCE_SYSTEM_BINARIES = "1"
        Write-Host "✓ Using Git from: $gitPath" -ForegroundColor Green
        return $true
    }

    Write-Host "⚠ Git not found in common locations. vcpkg may try to download its own tools." -ForegroundColor Yellow
    return $false
}

function Initialize-BuildEnvironment {
    Write-Host "Initializing build environment..." -ForegroundColor Cyan
    
    # Check for VS Build Tools
    $hasBuildTools = Test-VSBuildTools
    
    # Find and set vcpkg root if not already set
    if (-not $env:VCPKG_ROOT) {
        $vcpkgPath = Find-VcpkgInstallation
        if ($vcpkgPath) {
            $env:VCPKG_ROOT = $vcpkgPath
            Write-Host "✓ Set VCPKG_ROOT environment variable to: $vcpkgPath" -ForegroundColor Green
        } else {
            Write-Host "⚠ vcpkg not found automatically. Please install vcpkg or set VCPKG_ROOT manually." -ForegroundColor Yellow
            Write-Host "  Download vcpkg from: https://github.com/Microsoft/vcpkg" -ForegroundColor Cyan
        }
    } else {
        Write-Host "✓ VCPKG_ROOT already set to: $env:VCPKG_ROOT" -ForegroundColor Green
    }
    
    # Check if both are available
    if ($hasBuildTools -and $env:VCPKG_ROOT) {
        Write-Host "✓ Build environment ready: VS Build Tools and vcpkg both available" -ForegroundColor Green
    } elseif (-not $hasBuildTools) {
        Write-Host "⚠ VS Build Tools not found. Some build operations may fail." -ForegroundColor Yellow
        Write-Host "  Install from: https://visualstudio.microsoft.com/downloads/#build-tools-for-visual-studio-2022" -ForegroundColor Cyan
    } elseif (-not $env:VCPKG_ROOT) {
        Write-Host "⚠ vcpkg not found. Package management may not work." -ForegroundColor Yellow
    }

    Initialize-GitEnvironment | Out-Null
    
    Write-Host "" # Empty line for better readability
}

# Initialize build environment when script starts
Initialize-BuildEnvironment

function Show-Help {
    Write-Host "Available targets:" -ForegroundColor Green
    Write-Host "  all (default) - Configure and build the project"
    Write-Host "  configure     - Configure the build system with CMake"
    Write-Host "  build         - Build the project"
    Write-Host "  clean         - Remove the build directory"
    Write-Host "  rebuild       - Clean and rebuild from scratch"
    Write-Host "  debug         - Build with Debug configuration"
    Write-Host "  release       - Build with Release configuration"
    Write-Host "  vcpkg-config  - Configure project with vcpkg (clean configure)"
    Write-Host "  test          - Build and run all CTest tests"
    Write-Host "  test-hydra    - Build and run the Hydra rendered-image regression test"
    Write-Host "  update-hydra-golden - Build and refresh the Hydra golden image"
    Write-Host "  install       - Install the project"
    Write-Host "  run-triangle  - Run the Triangle example"
    Write-Host "  run-mesh      - Run the Mesh example"
    Write-Host "  run-mesh-direct - Run the MeshDirect example"
    Write-Host "  run-gpu-cull - Run the GPU Culling example"
    Write-Host "  run-deferred - Run the Deferred Shading example"
    Write-Host ""
    Write-Host "Available generators:" -ForegroundColor Green
    Write-Host "  -Generator auto    - Auto-detect best generator (default)"
    Write-Host "  -Generator vs      - Visual Studio generator"
    Write-Host "  -Generator ninja   - Ninja generator (fast builds)"
    Write-Host "  -Generator nmake   - NMake generator"
    Write-Host ""
    Write-Host "Usage examples:"
    Write-Host "  .\make.ps1                              # Build with default settings"
    Write-Host "  .\make.ps1 release                      # Build release configuration"
    Write-Host "  .\make.ps1 -Config Release              # Alternative release build"
    Write-Host "  .\make.ps1 -Generator ninja             # Use Ninja generator"
    Write-Host "  .\make.ps1 run-deferred -Generator ninja # Run with Ninja"
    Write-Host "  .\make.ps1 clean                        # Clean build directory"
}

function Test-Ninja {
    try {
        $null = Get-Command ninja -ErrorAction Stop
        return $true
    } catch {
        return $false
    }
}

function Install-Ninja {
    Write-Host "Ninja not found. Installing via winget..." -ForegroundColor Yellow
    winget install Ninja-build.Ninja
    if ($LASTEXITCODE -eq 0) {
        Write-Host "Ninja installed successfully" -ForegroundColor Green
        # Refresh PATH
        $env:PATH = [System.Environment]::GetEnvironmentVariable("PATH", "Machine") + ";" + [System.Environment]::GetEnvironmentVariable("PATH", "User")
        return $true
    } else {
        Write-Host "Failed to install Ninja" -ForegroundColor Red
        return $false
    }
}

function Test-Compiler {
    try {
        # Check for Visual Studio compiler
        $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
        if (Test-Path $vsWhere) {
            $installPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
            if ($installPath) {
                Write-Host "Found Visual Studio with C++ tools at: $installPath" -ForegroundColor Green
                return $true
            }
        }
        
        # Fallback: check for cl.exe in PATH
        $null = Get-Command cl -ErrorAction Stop
        Write-Host "Found MSVC compiler in PATH" -ForegroundColor Green
        return $true
    } catch {
        Write-Host "No MSVC compiler found" -ForegroundColor Red
        return $false
    }
}

function Initialize-VSEnvironment {
    # Try to find and initialize Visual Studio environment
    $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    
    if (Test-Path $vsWhere) {
        $installPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($installPath) {
            $vcvarsPath = Join-Path $installPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vcvarsPath) {
                Write-Host "Initializing Visual Studio environment..." -ForegroundColor Yellow
                # Import VS environment variables
                $tempFile = [System.IO.Path]::GetTempFileName()
                cmd /c "`"$vcvarsPath`" && set" | Out-File -FilePath $tempFile -Encoding ascii
                Get-Content $tempFile | ForEach-Object {
                    if ($_ -match "^([^=]+)=(.*)$") {
                        [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2])
                    }
                }
                Remove-Item $tempFile
                return $true
            }
        }
    }
    
    Write-Host "Could not initialize Visual Studio environment" -ForegroundColor Yellow
    return $false
}

function Install-BuildTools {
    Write-Host "Visual Studio Build Tools not found." -ForegroundColor Red
    Write-Host "Please install Visual Studio Build Tools or Visual Studio with C++ workload." -ForegroundColor Yellow
    Write-Host "You can download it from: https://visualstudio.microsoft.com/downloads/" -ForegroundColor Cyan
    exit 1
}

function Get-CMakeGenerator {
    param([string]$RequestedGenerator)
    
    switch ($RequestedGenerator.ToLower()) {
        "ninja" {
            if (-not (Test-Ninja)) {
                $install = Read-Host "Ninja not found. Install it now? (y/N)"
                if ($install -eq 'y' -or $install -eq 'Y') {
                    if (-not (Install-Ninja)) {
                        Write-Error "Cannot use Ninja generator without Ninja installed"
                        exit 1
                    }
                } else {
                    Write-Error "Ninja generator requires Ninja to be installed"
                    exit 1
                }
            }
            return @{
                Generator = "Ninja"
                Platform = $null
                UsesConfig = $true
            }
        }
        "vs" {
            # Detect Visual Studio version
            $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
            $generator = "Visual Studio 18 2026"  # Default to 2026 as fallback
            
            if (Test-Path $vsWhere) {
                $installPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
                if ($installPath -match "\\(\d+)\\") {
                    $majorVersion = $matches[1]
                    switch ($majorVersion) {
                        "18" { $generator = "Visual Studio 18 2026" }  # VS 2022 Build Tools use v16 generator
                        "17" { $generator = "Visual Studio 17 2022" }
                        "16" { $generator = "Visual Studio 16 2019" }
                        "15" { $generator = "Visual Studio 15 2017" }
                        default { $generator = "Visual Studio 18 2026" }
                    }
                    Write-Host "Detected Visual Studio version: $majorVersion -> $generator" -ForegroundColor Yellow
                }
            }
            
            return @{
                Generator = $generator
                Platform = "x64"
                UsesConfig = $false
            }
        }
        "nmake" {
            return @{
                Generator = "NMake Makefiles"
                Platform = $null
                UsesConfig = $true
            }
        }
        "auto" {
            # Prefer Ninja if available, then Visual Studio
            if (Test-Ninja) {
                Write-Host "Auto-detected: Using Ninja generator" -ForegroundColor Yellow
                return @{
                    Generator = "Ninja"
                    Platform = $null
                    UsesConfig = $true
                }
            } elseif (Test-Compiler) {
                Write-Host "Auto-detected: Using Visual Studio generator" -ForegroundColor Yellow
                return Get-CMakeGenerator "vs"
            } else {
                Write-Error "No suitable generator found"
                exit 1
            }
        }
        default {
            Write-Error "Unknown generator: $RequestedGenerator"
            exit 1
        }
    }
}

function Invoke-Configure {
    Write-Host "Configuring build system with vcpkg..." -ForegroundColor Green
    Initialize-GitEnvironment | Out-Null
    
    # Check for vcpkg
    if (-not $env:VCPKG_ROOT) {
        Write-Host "VCPKG_ROOT environment variable not set. Attempting to find vcpkg..." -ForegroundColor Yellow
        $vcpkgPath = Find-VcpkgInstallation
        if ($vcpkgPath) {
            $env:VCPKG_ROOT = $vcpkgPath
            Write-Host "✓ Found and set VCPKG_ROOT to: $vcpkgPath" -ForegroundColor Green
        } else {
            Write-Error "vcpkg not found. Please install vcpkg or set VCPKG_ROOT environment variable."
            Write-Host "Download vcpkg from: https://github.com/Microsoft/vcpkg" -ForegroundColor Cyan
            exit 1
        }
    }
    
    if (-not (Test-Path $env:VCPKG_ROOT)) {
        Write-Error "vcpkg directory not found at: $env:VCPKG_ROOT"
        Write-Host "Please verify your vcpkg installation or update VCPKG_ROOT." -ForegroundColor Yellow
        exit 1
    }
    
    Write-Host "Using vcpkg from: $env:VCPKG_ROOT" -ForegroundColor Green
    
    # Check for compilers first
    if (-not (Test-Compiler)) {
        Install-BuildTools
        return
    }
    
    # Initialize VS environment to ensure compilers are available
    Initialize-VSEnvironment
    
    # Clean build directory if generator changed
    if (Test-Path "$BUILD_DIR/CMakeCache.txt") {
        $cacheContent = Get-Content "$BUILD_DIR/CMakeCache.txt" -ErrorAction SilentlyContinue
        $currentGenerator = $cacheContent | Where-Object { $_ -match "CMAKE_GENERATOR:INTERNAL=(.+)" } | ForEach-Object { $matches[1] }
        
        $genInfo = Get-CMakeGenerator $Generator
        if ($currentGenerator -and $currentGenerator -ne $genInfo.Generator) {
            Write-Host "Generator changed from '$currentGenerator' to '$($genInfo.Generator)'. Cleaning build directory..." -ForegroundColor Yellow
            if (Test-Path $BUILD_DIR) {
                Remove-Item -Recurse -Force $BUILD_DIR
            }
        }
    }
    
    # Get the appropriate generator
    $genInfo = Get-CMakeGenerator $Generator
    
    Write-Host "Using generator: $($genInfo.Generator)" -ForegroundColor Yellow
    
    # Build CMake command with vcpkg toolchain
    $toolchainFile = Join-Path $env:VCPKG_ROOT "scripts\buildsystems\vcpkg.cmake"
    $cmakeArgs = @("-B", $BUILD_DIR, "-G", $genInfo.Generator, "-DCMAKE_TOOLCHAIN_FILE=$toolchainFile")
    
    # Add platform if needed
    if ($genInfo.Platform) {
        $cmakeArgs += @("-A", $genInfo.Platform)
    }
    
    # Add configuration for single-config generators
    if ($genInfo.UsesConfig) {
        $cmakeArgs += "-DCMAKE_BUILD_TYPE=$Config"
    }
    
    # Configure runtime library based on build type
    if ($Config -eq "Debug") {
        Write-Host "Using Debug runtime library (/MDd) for Debug build" -ForegroundColor Yellow
        $cmakeArgs += @(
            "-DCMAKE_CXX_FLAGS=/EHsc /MDd",
            "-DCMAKE_C_FLAGS=/MDd",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebugDLL",
            "-DCMAKE_CXX_FLAGS_DEBUG=/Od /Zi /MDd",
            "-DCMAKE_C_FLAGS_DEBUG=/Od /Zi /MDd"
        )
    } else {
        Write-Host "Using Release runtime library (/MD) for Release build" -ForegroundColor Yellow
        $cmakeArgs += @(
            "-DCMAKE_CXX_FLAGS=/EHsc /MD",
            "-DCMAKE_C_FLAGS=/MD",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL"
        )
    }
    
    Write-Host "CMake command: cmake $($cmakeArgs -join ' ')" -ForegroundColor Cyan
    & cmake @cmakeArgs
    
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Configuration failed"
        exit 1
    }
}

function Test-BuildIsConfiguredForCurrentSettings {
    return Test-Path "$BUILD_DIR/CMakeCache.txt"
}

function Invoke-EnsureConfigured {
    Initialize-VSEnvironment | Out-Null

    if (Test-BuildIsConfiguredForCurrentSettings) {
        Write-Host "Using existing CMake configuration in '$BUILD_DIR'." -ForegroundColor Green
        return
    }

    Invoke-Configure
}

function Invoke-BuildTarget {
    param(
        [string]$TargetName
    )

    Invoke-EnsureConfigured
    Write-Host "Building target '$TargetName' with $Config configuration..." -ForegroundColor Yellow
    $cores = [Environment]::ProcessorCount
    $genInfo = Get-CMakeGenerator $Generator

    if ($genInfo.UsesConfig) {
        cmake --build $BUILD_DIR --target $TargetName -j $cores
    } else {
        cmake --build $BUILD_DIR --target $TargetName --config $Config -j $cores
    }

    if ($LASTEXITCODE -ne 0) {
        Write-Error "Build failed"
        exit 1
    }
}

function Invoke-Build {
    Invoke-EnsureConfigured
    Write-Host "Building project with $Config configuration..." -ForegroundColor Yellow
    $cores = [Environment]::ProcessorCount
    
    # Get generator info to determine build command
    $genInfo = Get-CMakeGenerator $Generator
    
    if ($genInfo.UsesConfig) {
        # Single-config generators (Ninja, NMake) - config was set during configure
        cmake --build $BUILD_DIR -j $cores
    } else {
        # Multi-config generators (Visual Studio) - specify config during build
        cmake --build $BUILD_DIR --config $Config -j $cores
    }
    
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Build failed"
        exit 1
    }
}

function Invoke-Clean {
    Write-Host "Cleaning build directory..." -ForegroundColor Yellow
    if (Test-Path $BUILD_DIR) {
        Remove-Item -Recurse -Force $BUILD_DIR
        Write-Host "Build directory cleaned" -ForegroundColor Green
    } else {
        Write-Host "Build directory doesn't exist, nothing to clean" -ForegroundColor Yellow
    }
}

function Invoke-Rebuild {
    Invoke-Clean
    Invoke-Build
}

function Invoke-VcpkgConfigure {
    Write-Host "Configuring project with vcpkg (clean configure)..." -ForegroundColor Green
    
    # Check for vcpkg
    if (-not $env:VCPKG_ROOT) {
        Write-Host "VCPKG_ROOT environment variable not set. Attempting to find vcpkg..." -ForegroundColor Yellow
        $vcpkgPath = Find-VcpkgInstallation
        if ($vcpkgPath) {
            $env:VCPKG_ROOT = $vcpkgPath
            Write-Host "✓ Found and set VCPKG_ROOT to: $vcpkgPath" -ForegroundColor Green
        } else {
            Write-Error "vcpkg not found. Please install vcpkg or set VCPKG_ROOT environment variable."
            Write-Host "Download vcpkg from: https://github.com/Microsoft/vcpkg" -ForegroundColor Cyan
            exit 1
        }
    }
    
    if (-not (Test-Path $env:VCPKG_ROOT)) {
        Write-Error "vcpkg directory not found at: $env:VCPKG_ROOT"
        Write-Host "Please verify your vcpkg installation or update VCPKG_ROOT." -ForegroundColor Yellow
        exit 1
    }
    
    Write-Host "vcpkg root: $env:VCPKG_ROOT" -ForegroundColor Yellow
    
    # Clean build directory if it exists
    if (Test-Path $BUILD_DIR) {
        Write-Host "Cleaning existing build directory..." -ForegroundColor Yellow
        Remove-Item -Recurse -Force $BUILD_DIR
    }
    
    # Force reconfigure
    Invoke-Configure
    
    Write-Host "vcpkg configuration completed successfully!" -ForegroundColor Green
    Write-Host "To build, run: .\make.ps1 build" -ForegroundColor Cyan
}

function Invoke-Install {
    Write-Host "Installing project..." -ForegroundColor Yellow
    cmake --install $BUILD_DIR --config $Config
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Installation failed"
        exit 1
    }
}

function Invoke-Test {
    Invoke-Build
    Write-Host "Running CTest suite..." -ForegroundColor Yellow
    $genInfo = Get-CMakeGenerator $Generator

    if ($genInfo.UsesConfig) {
        ctest --test-dir $BUILD_DIR --output-on-failure
    } else {
        ctest --test-dir $BUILD_DIR --output-on-failure -C $Config
    }

    if ($LASTEXITCODE -ne 0) {
        Write-Error "CTest failed"
        exit 1
    }
}

function Get-HydraTestExecutablePath {
    $candidatePaths = @(
        (Join-Path $BUILD_DIR "tests\hydra\HdWolfiRenderedImageTest.exe"),
        (Join-Path $BUILD_DIR "tests\hydra\$Config\HdWolfiRenderedImageTest.exe")
    )

    foreach ($candidate in $candidatePaths) {
        if (Test-Path $candidate) {
            return $candidate
        }
    }

    return $null
}

function Sync-HydraTestRuntime {
    param(
        [string]$ExePath
    )

    if (-not $ExePath) {
        return
    }

    $exeDir = Split-Path -Path $ExePath -Parent
    $hdWolfiCandidates = @(
        (Join-Path $BUILD_DIR "bin\\hdWolfi.dll"),
        (Join-Path $BUILD_DIR "src\\hydra\\$Config\\hdWolfi.dll"),
        (Join-Path $BUILD_DIR "src\\hydra\\hdWolfi.dll")
    )

    foreach ($candidate in $hdWolfiCandidates) {
        if (Test-Path $candidate) {
            Copy-Item -Path $candidate -Destination (Join-Path $exeDir "hdWolfi.dll") -Force
            return
        }
    }

    Write-Warning "Could not find a freshly built hdWolfi.dll to copy next to the Hydra test executable."
}

function Invoke-HydraTest {
    param(
        [switch]$UpdateGolden
    )

    Invoke-Build

    $exePath = Get-HydraTestExecutablePath
    if (-not $exePath) {
        Write-Error "HdWolfiRenderedImageTest executable not found after build"
        exit 1
    }

    Sync-HydraTestRuntime -ExePath $exePath

    if ($UpdateGolden) {
        Write-Host "Updating Hydra golden image..." -ForegroundColor Yellow
        $env:WOLFI_UPDATE_GOLDEN = "1"
    }

    try {
        & $exePath
    } finally {
        if ($UpdateGolden) {
            Remove-Item Env:\WOLFI_UPDATE_GOLDEN -ErrorAction SilentlyContinue
        }
    }

    if ($LASTEXITCODE -ne 0) {
        Write-Error "Hydra rendered-image test failed"
        exit 1
    }
}

function Invoke-RunTriangle {
    Invoke-Build
    Write-Host "Running Triangle example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\triangle\Triangle.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "Triangle executable not found at $exePath"
        exit 1
    }
}

function Invoke-RunMesh {
    Invoke-Build
    Write-Host "Running Mesh example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\Mesh.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "Mesh executable not found at $exePath"
        exit 1
    }
}

function Invoke-RunMeshDirect {
    Invoke-Build
    Write-Host "Running MeshDirect example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\MeshDirect.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "MeshDirect executable not found at $exePath"
        exit 1
    }
}

function Invoke-RunMeshIndirect {
    Invoke-Build
    Write-Host "Running MeshIndirect example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\$Config\MeshIndirect.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "MeshIndirect executable not found at $exePath"
        exit 1
    }
}

function Invoke-RunGpuCulling {
    Invoke-Build
    Write-Host "Running GpuCulling example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\$Config\MeshGpuCull.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "MeshGpuCulling executable not found at $exePath"
        exit 1
    }
}

function Invoke-RunDeferred {
    Invoke-Build
    Write-Host "Running Deferred Rendering example..." -ForegroundColor Yellow
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\Deferred.exe"#"src\examples\mesh\$Config\Deferred.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "Deferred executable not found at $exePath"
        exit 1
    }
}

# Main execution logic
switch ($Target.ToLower()) {
    "all" { 
        Invoke-Build 
    }
    "configure" { 
        Invoke-Configure 
    }
    "build" { 
        Invoke-Build 
    }
    "clean" { 
        Invoke-Clean 
    }
    "rebuild" { 
        Invoke-Rebuild 
    }
    "debug" { 
        $Config = "Debug"
        Invoke-Build 
    }
    "release" { 
        $Config = "Release"
        Invoke-Build 
    }
    "vcpkg-config" { 
        Invoke-VcpkgConfigure 
    }
    "install" { 
        Invoke-Install 
    }
    "test" {
        Invoke-Test
    }
    "test-hydra" {
        Invoke-HydraTest
    }
    "update-hydra-golden" {
        Invoke-HydraTest -UpdateGolden
    }
    "run-triangle" { 
        Invoke-RunTriangle 
    }
    "run-mesh" { 
        Invoke-RunMesh 
    }
    "run-mesh-direct" { 
        Invoke-RunMeshDirect 
    }
    "run-mesh-indirect" { 
        Invoke-RunMeshIndirect 
    }
    "run-gpu-culling" { 
        Invoke-RunGpuCulling 
    }
    "run-deferred" { 
        Invoke-RunDeferred 
    }
    "help" { 
        Show-Help 
    }
    default { 
        Write-Error "Unknown target: $Target"
        Show-Help
        exit 1
    }
}
