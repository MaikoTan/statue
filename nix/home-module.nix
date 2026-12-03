self:
{ config, lib, pkgs, ... }:

let
  cfg = config.programs.statue;
  defaultPkg = self.packages.${pkgs.stdenv.hostPlatform.system}.default;

  desktopContent = ''
    [Desktop Entry]
    Type=Application
    Name=Statue
    GenericName=Screenshot and Pin Tool
    Comment=Wayland/KWin Snipaste-like screenshot, annotation, OCR, and pin tool
    Exec=${cfg.package}/bin/statue capture
    Icon=spectacle
    Terminal=false
    Categories=Utility;Graphics;
    StartupNotify=false
    X-KDE-GlobalAccel-CommandShortcut=true
    Actions=Capture;OcrCapture;PinClipboard;TogglePins;

    [Desktop Action Capture]
    Name=Take Screenshot
    Exec=${cfg.package}/bin/statue capture
    X-KDE-Shortcuts=${cfg.shortcuts.capture}

    [Desktop Action OcrCapture]
    Name=OCR Screenshot
    Exec=${cfg.package}/bin/statue ocr
    X-KDE-Shortcuts=${cfg.shortcuts.ocr}

    [Desktop Action PinClipboard]
    Name=Pin Clipboard Image
    Exec=${cfg.package}/bin/statue pin-clipboard
    X-KDE-Shortcuts=${cfg.shortcuts.pinClipboard}

    [Desktop Action TogglePins]
    Name=Toggle Pinned Windows
    Exec=${cfg.package}/bin/statue toggle-pins
    X-KDE-Shortcuts=${cfg.shortcuts.togglePins}
  '';
in
{
  options.programs.statue = {
    enable = lib.mkEnableOption "Statue screenshot and pin tool for Wayland/KWin";

    package = lib.mkOption {
      type = lib.types.package;
      default = defaultPkg;
      description = "The statue package to install.";
    };

    daemon.enable = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = "Whether to enable the statue systemd user daemon.";
    };

    shortcuts = {
      capture = lib.mkOption {
        type = lib.types.str;
        default = "Meta+Shift+A";
        description = "KDE global shortcut for screenshot capture.";
      };
      ocr = lib.mkOption {
        type = lib.types.str;
        default = "Meta+Shift+O";
        description = "KDE global shortcut for region OCR.";
      };
      pinClipboard = lib.mkOption {
        type = lib.types.str;
        default = "Meta+Shift+P";
        description = "KDE global shortcut for pinning clipboard image.";
      };
      togglePins = lib.mkOption {
        type = lib.types.str;
        default = "Meta+Shift+H";
        description = "KDE global shortcut for toggling pinned windows.";
      };
    };
  };

  config = lib.mkIf cfg.enable {
    home.packages = [ cfg.package ];

    xdg.dataFile."applications/org.statue.App.desktop".text = desktopContent;
    xdg.dataFile."kglobalaccel/org.statue.App.desktop".text = desktopContent;

    systemd.user.services.statue-daemon = lib.mkIf cfg.daemon.enable {
      Unit = {
        Description = "Statue Screenshot & Pin Daemon";
        PartOf = [ "graphical-session.target" ];
        After = [ "graphical-session.target" ];
      };
      Service = {
        ExecStart = "${cfg.package}/bin/statue daemon";
        Restart = "on-failure";
        RestartSec = 2;
      };
      Install = {
        WantedBy = [ "graphical-session.target" ];
      };
    };
  };
}
