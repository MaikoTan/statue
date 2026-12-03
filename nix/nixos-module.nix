self:
{ config, lib, pkgs, ... }:

let
  cfg = config.programs.statue;
  defaultPkg = self.packages.${pkgs.stdenv.hostPlatform.system}.default;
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
      description = "Whether to enable the statue systemd user daemon for instant shortcuts and pin management.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];

    systemd.user.services.statue-daemon = lib.mkIf cfg.daemon.enable {
      description = "Statue Screenshot & Pin Daemon";
      partOf = [ "graphical-session.target" ];
      after = [ "graphical-session.target" ];
      wantedBy = [ "graphical-session.target" ];
      serviceConfig = {
        ExecStart = "${cfg.package}/bin/statue daemon";
        Restart = "on-failure";
        RestartSec = 2;
      };
    };
  };
}
