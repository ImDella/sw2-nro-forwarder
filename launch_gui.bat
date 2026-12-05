@echo off
setlocal
cd /d "%~dp0"

python --version >nul 2>&1
if errorlevel 1 (
    echo ERROR: Python 3 was not found in PATH.
    echo Install Python 3 from https://www.python.org/ and check "Add Python to PATH".
    pause
    exit /b 1
)

python -c "import PIL, customtkinter" >nul 2>&1
if errorlevel 1 (
    echo Required packages ^(Pillow / CustomTkinter^) are not installed. Installing requirements...
    echo Run manually if needed: pip install -r "%~dp0requirements.txt"
    python -m pip install -r "%~dp0requirements.txt"
    if errorlevel 1 (
        echo ERROR: Could not install required packages. Run: pip install -r "%~dp0requirements.txt"
        pause
        exit /b 1
    )
)

python "%~dp0gui.py"
if errorlevel 1 (
    echo.
    echo GUI exited with an error.
    pause
    exit /b 1
)
