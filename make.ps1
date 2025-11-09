param(
    [Parameter(Position=0)]
    [string]$Target = "all",
    
    [string]$Config = "Debug"
)

# Build directory
$BUILD_DIR = "build"

function Show-Help {
    Write-Host "Available targets:" -ForegroundColor Green
    Write-Host "  all (default) - Configure and build the project"
    Write-Host "  configure     - Configure the build system with CMake"
    Write-Host "  build         - Build the project"
    Write-Host "  clean         - Remove the build directory"
    Write-Host "  rebuild       - Clean and rebuild from scratch"
    Write-Host "  debug         - Build with Debug configuration"
    Write-Host "  release       - Build with Release configuration"
    Write-Host "  install       - Install the project"
    Write-Host "  run-triangle  - Run the Triangle example"
    Write-Host "  run-mesh      - Run the Mesh example"
    Write-Host "  run-mesh-direct - Run the MeshDirect example"
    Write-Host ""
    Write-Host "Usage examples:"
    Write-Host "  .\build.ps1                    # Build with default settings"
    Write-Host "  .\build.ps1 release            # Build release configuration"
    Write-Host "  .\build.ps1 -Config Release    # Alternative release build"
    Write-Host "  .\build.ps1 clean              # Clean build directory"
}

function Test-Compiler {
    # Check for Visual Studio installations
    $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    
    if (Test-Path $vsWhere) {
        $vsInstalls = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vsInstalls) {
            Write-Host "Found Visual Studio with C++ tools at: $vsInstalls" -ForegroundColor Green
            return $true
        }
    }
    
    # Check for standalone build tools
    $buildTools = Get-ItemProperty "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*" -ErrorAction SilentlyContinue | 
                  Where-Object { $_.DisplayName -like "*Visual Studio*Build Tools*" -or $_.DisplayName -like "*Microsoft C++ Build Tools*" }
    
    if ($buildTools) {
        Write-Host "Found Visual Studio Build Tools" -ForegroundColor Green
        return $true
    }
    
    return $false
}

function Install-BuildTools {
    Write-Host "No C++ compiler found. You need to install Visual Studio or Visual Studio Build Tools." -ForegroundColor Red
    Write-Host ""
    Write-Host "Options to install a C++ compiler:" -ForegroundColor Yellow
    Write-Host "1. Install Visual Studio Community (recommended):"
    Write-Host "   winget install Microsoft.VisualStudio.2022.Community"
    Write-Host ""
    Write-Host "2. Install just the Build Tools:"
    Write-Host "   winget install Microsoft.VisualStudio.2022.BuildTools"
    Write-Host ""
    Write-Host "3. Install via Visual Studio Installer (manual):"
    Write-Host "   - Download from: https://visualstudio.microsoft.com/downloads/"
    Write-Host "   - Make sure to include 'C++ build tools' workload"
    Write-Host ""
    
    $response = Read-Host "Would you like to install Visual Studio Build Tools now? (y/N)"
    if ($response -eq 'y' -or $response -eq 'Y') {
        Write-Host "Installing Visual Studio Build Tools..." -ForegroundColor Yellow
        winget install Microsoft.VisualStudio.2022.BuildTools
        if ($LASTEXITCODE -eq 0) {
            Write-Host "Build Tools installed. Please restart your terminal and run the script again." -ForegroundColor Green
            exit 0
        } else {
            Write-Error "Failed to install Build Tools"
            exit 1
        }
    } else {
        Write-Host "Please install a C++ compiler and try again." -ForegroundColor Yellow
        exit 1
    }
}

function Initialize-VSEnvironment {
    $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    
    if (Test-Path $vsWhere) {
        $vsPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vsPath) {
            $vcvarsPath = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vcvarsPath) {
                Write-Host "Setting up Visual Studio environment..." -ForegroundColor Yellow
                
                # Run vcvars64.bat and capture environment variables
                $tempFile = [System.IO.Path]::GetTempFileName()
                cmd /c "`"$vcvarsPath`" && set" > $tempFile
                
                # Parse and set environment variables
                Get-Content $tempFile | ForEach-Object {
                    if ($_ -match '^([^=]+)=(.*)$') {
                        $name = $matches[1]
                        $value = $matches[2]
                        # Only set important compiler-related variables
                        if ($name -match '^(PATH|INCLUDE|LIB|LIBPATH|WindowsSdkDir|VCToolsInstallDir|Platform|PROCESSOR_ARCHITECTURE)$') {
                            [Environment]::SetEnvironmentVariable($name, $value, 'Process')
                        }
                    }
                }
                
                Remove-Item $tempFile
                return $true
            }
        }
    }
    return $false
}

function Invoke-Configure {
    Write-Host "Configuring build system..." -ForegroundColor Yellow
    
    # Check for compilers first
    if (-not (Test-Compiler)) {
        Install-BuildTools
        return
    }
    
    # Try to find Ninja
    $ninjaPath = ""
    $ninjaAvailable = $false
    
    # First check if ninja is in PATH
    try {
        $null = Get-Command ninja -ErrorAction Stop
        $ninjaAvailable = $true
        Write-Host "Found Ninja in PATH" -ForegroundColor Green
    }
    catch {
        # Try to find ninja in WinGet packages
        $wingetNinja = Get-ChildItem -Path "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Name "ninja.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($wingetNinja) {
            $ninjaPath = Join-Path "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" $ninjaNinja
            if (Test-Path $ninjaPath) {
                $env:PATH = "$(Split-Path $ninjaPath);$env:PATH"
                $ninjaAvailable = $true
                Write-Host "Found Ninja in WinGet packages and added to PATH" -ForegroundColor Green
            }
        }
    }
    
    if ($ninjaAvailable) {
        # Initialize Visual Studio environment for Ninja
        if (Initialize-VSEnvironment) {
            # Set C++ flags to handle exceptions properly
            $env:CXXFLAGS = "/EHsc"
            cmake -B $BUILD_DIR -GNinja -DCMAKE_CXX_FLAGS="/EHsc"
        } else {
            Write-Host "Failed to initialize VS environment, falling back to Visual Studio generator" -ForegroundColor Yellow
            cmake -B $BUILD_DIR -G "Visual Studio 17 2022" -A x64 -DCMAKE_CXX_FLAGS="/EHsc"
        }
    } else {
        Write-Host "Ninja not found, using Visual Studio generator" -ForegroundColor Yellow
        cmake -B $BUILD_DIR -G "Visual Studio 17 2022" -A x64 -DCMAKE_CXX_FLAGS="/EHsc"
    }
    
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Configuration failed"
        exit 1
    }
}

function Invoke-Build {
    Invoke-Configure
    Write-Host "Building project with $Config configuration..." -ForegroundColor Yellow
    $cores = [Environment]::ProcessorCount
    cmake --build $BUILD_DIR --config $Config -j $cores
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

function Invoke-Install {
    Write-Host "Installing project..." -ForegroundColor Yellow
    cmake --install $BUILD_DIR --config $Config
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Installation failed"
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
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\MeshIndirect.exe"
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
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\MeshGpuCulling.exe"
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
    $exePath = Join-Path $BUILD_DIR "src\examples\mesh\MeshDeferred.exe"
    if (Test-Path $exePath) {
        & $exePath
    } else {
        Write-Error "MeshDeferred executable not found at $exePath"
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
    "install" { 
        Invoke-Install 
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
    "help" { 
        Show-Help 
    }
    default { 
        Write-Error "Unknown target: $Target"
        Show-Help
        exit 1
    }
}