<#
.SYNOPSIS
Controls individual LEDs from Windows PowerShell 5.1 or PowerShell 7.

.DESCRIPTION
Supply the controller hostname, string, starting LED, count, red, green,
blue, and intensity. String 0 is the onboard LED and requires start 0 and
count 1. Strings 1-4 accept LEDs 0-2047. RGB channels are 0-255 and intensity
is a percentage from 0-100.

Preview changes take effect immediately in RAM. Use -Save with pixel
arguments to preview the range and then save. Use -SaveOnly to save the
controller's current settings without changing any pixels. Both forms save
all pixel settings to flash, including previews made from the web interface.

.EXAMPLE
.\scripts\command_controller.ps1 led_controller.lan 1 0 10 255 0 0 50
Previews LEDs 0 through 9 on external string 1 at 50% intensity.

.EXAMPLE
.\scripts\command_controller.ps1 led_controller.lan 1 0 10 255 0 0 50 -Preview
Uses the explicit preview switch. Preview is also the default.

.EXAMPLE
.\scripts\command_controller.ps1 led_controller.lan 1 0 10 255 0 0 50 -Save
Previews the range and saves all pixel settings to flash.

.EXAMPLE
.\scripts\command_controller.ps1 led_controller.lan -SaveOnly
Saves all current pixel settings to flash.

.EXAMPLE
Get-Help .\scripts\command_controller.ps1 -Full
Shows usage and examples.
#>

[CmdletBinding(DefaultParameterSetName = 'Preview')]
param(
    # PowerShell reserves $Host for the current shell host.
    [Parameter(Mandatory, Position = 0)]
    [ValidateNotNullOrEmpty()]
    [string]$ControllerHost,

    [Parameter(Mandatory, Position = 1, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 1, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 4)]
    [int]$String,

    [Parameter(Mandatory, Position = 2, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 2, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 2047)]
    [int]$Start,

    [Parameter(Mandatory, Position = 3, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 3, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(1, 2048)]
    [int]$Count,

    [Parameter(Mandatory, Position = 4, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 4, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 255)]
    [int]$Red,

    [Parameter(Mandatory, Position = 5, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 5, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 255)]
    [int]$Green,

    [Parameter(Mandatory, Position = 6, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 6, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 255)]
    [int]$Blue,

    [Parameter(Mandatory, Position = 7, ParameterSetName = 'Preview')]
    [Parameter(Mandatory, Position = 7, ParameterSetName = 'PreviewAndSave')]
    [ValidateRange(0, 100)]
    [int]$Intensity,

    [Parameter(ParameterSetName = 'Preview')]
    [switch]$Preview,

    [Parameter(Mandatory, ParameterSetName = 'PreviewAndSave')]
    [switch]$Save,

    [Parameter(Mandatory, ParameterSetName = 'SaveOnly')]
    [switch]$SaveOnly
)

# Both web actions use POST. Turn request failures into terminating errors.
$baseUri = "http://${ControllerHost}"

if (-not $SaveOnly) {
    # Validate the whole range before sending the first update.
    $end = $Start + $Count
    if ($end -gt 2048 -or ($String -eq 0 -and ($Start -ne 0 -or $Count -ne 1))) {
        throw 'Use start 0 and count 1 for string 0, or keep the range within LEDs 0-2047 for strings 1-4.'
    }

    # Each POST previews one pixel. If one fails, earlier previews remain in
    # RAM and the terminating error skips the flash save.
    for ($led = $Start; $led -lt $end; $led++) {
        $uri = "$baseUri/api/pixel?string=$String&led=$led&red=$Red&green=$Green&blue=$Blue&intensity=$Intensity"
        try {
            Invoke-RestMethod -Uri $uri -Method Post -TimeoutSec 30 -ErrorAction Stop | Out-Null
        } catch {
            throw "${ControllerHost}: Preview failed for string $String, LED $led. Earlier previews may still be in RAM. $($_.Exception.Message)"
        }
        Write-Output "${ControllerHost}: String $String, LED $led previewed."
    }
}

# Save once, after the range succeeds or immediately in save-only mode.
if ($Save -or $SaveOnly) {
    try {
        Invoke-RestMethod -Uri "$baseUri/api/save" -Method Post -TimeoutSec 30 -ErrorAction Stop | Out-Null
    } catch {
        throw "${ControllerHost}: Could not confirm that all pixel settings were saved. $($_.Exception.Message)"
    }
    Write-Output "${ControllerHost}: All pixel settings saved to flash."
} else {
    Write-Output "${ControllerHost}: Previewed $Count LED(s) in RAM. Use -SaveOnly to write pixel settings to flash."
}
