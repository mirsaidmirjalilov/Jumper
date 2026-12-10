@echo off
setlocal EnableDelayedExpansion
REM ============================================================================
REM  JUMPER - standalone build for the Nucleo-C031C6 (STM32C031C6, Cortex-M0+)
REM
REM  Needs arm-none-eabi-gcc.  Found in this order:
REM    1. the folder in the ARM_GCC_BIN environment variable
REM    2. arm-none-eabi-gcc on PATH
REM  Everything else (CMSIS headers, startup code, libraries) is in this folder.
REM ============================================================================
pushd "%~dp0"

set "GCC=arm-none-eabi-gcc"
set "OBJCOPY=arm-none-eabi-objcopy"
set "SIZE=arm-none-eabi-size"
if defined ARM_GCC_BIN (
    set "GCC=%ARM_GCC_BIN%\arm-none-eabi-gcc.exe"
    set "OBJCOPY=%ARM_GCC_BIN%\arm-none-eabi-objcopy.exe"
    set "SIZE=%ARM_GCC_BIN%\arm-none-eabi-size.exe"
) else (
    where arm-none-eabi-gcc >nul 2>nul
    if errorlevel 1 (
        echo ERROR: arm-none-eabi-gcc not found.
        echo   Install the Arm GNU Toolchain ^(arm-none-eabi^) and add its bin folder to PATH,
        echo   or set ARM_GCC_BIN to that bin folder, e.g.
        echo     set ARM_GCC_BIN=C:\Program Files ^(x86^)\Arm GNU Toolchain arm-none-eabi\14.2 rel1\bin
        popd & exit /b 1
    )
)

set "SOURCES="
for %%F in (*.c lib\*.c startup\startup.c) do set "SOURCES=!SOURCES! "%%F""

"%GCC%" -mcpu=cortex-m0plus -mthumb -mfloat-abi=soft -DSTM32C031xx ^
    -Os -g3 -std=c11 -Wall -Wextra -ffunction-sections -fdata-sections ^
    -I. -Ilib -Icmsis ^
    !SOURCES! ^
    --specs=nano.specs -Tstartup\link.ld -Wl,--gc-sections -Wl,-Map=Main.map ^
    -Wl,--print-memory-usage -o Main.elf -lm
if errorlevel 1 ( echo. & echo Build FAILED. & popd & exit /b 1 )
if not exist Main.elf ( echo Build FAILED: no Main.elf. & popd & exit /b 1 )

"%OBJCOPY%" -O ihex Main.elf Main.hex || ( echo HEX FAILED & popd & exit /b 1 )
"%OBJCOPY%" -O binary Main.elf Main.bin || ( echo BIN FAILED & popd & exit /b 1 )
echo.
"%SIZE%" Main.elf
echo.
echo Build OK: Main.elf, Main.hex, Main.bin
popd
exit /b 0
