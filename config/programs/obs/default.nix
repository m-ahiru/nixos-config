{ config, pkgs, lib, ... }:

let
  # Namen so, wie sie in OBS heißen
  overlayScene  = "Gameplay";
  overlaySource = "SNES Input";

  # obs-overlay on|off  -> blendet die Input-Overlay-Source ein/aus.
  # Wird von Hyprland (rules.lua, window.active) bei Fokuswechsel aufgerufen.
  # Gewünschter Zustand landet in einer Datei, Ausführung läuft unter flock:
  # Bei schnellem Alt-Tab gewinnt so immer der zuletzt gewünschte Zustand.
  obs-overlay = pkgs.writeShellApplication {
    name = "obs-overlay";
    runtimeInputs = with pkgs; [ obs-cmd util-linux coreutils ];
    text = ''
      case "''${1:-}" in
        on)  want=enable ;;
        off) want=disable ;;
        *)   echo "usage: obs-overlay on|off" >&2; exit 1 ;;
      esac

      # Passwort liegt außerhalb vom Repo:
      #   ~/.config/obs-cmd.env  ->  OBS_WEBSOCKET_URL=obsws://localhost:4455/PASSWORT
      env_file="''${XDG_CONFIG_HOME:-$HOME/.config}/obs-cmd.env"
      if [ -f "$env_file" ]; then
        # shellcheck disable=SC1090
        . "$env_file"
        export OBS_WEBSOCKET_URL
      fi

      run="''${XDG_RUNTIME_DIR:-/tmp}"
      echo "$want" > "$run/obs-overlay.state"

      exec 9>"$run/obs-overlay.lock"
      flock 9
      obs-cmd scene-item "$(cat "$run/obs-overlay.state")" \
        ${lib.escapeShellArg overlayScene} ${lib.escapeShellArg overlaySource} >/dev/null 2>&1 || true
    '';
  };
  # DaemonBite SNES-USB-Adapter (Arduino Leonardo) als SDL-Gamepad bekannt machen.
  # Ohne Mapping ist er für SDL nur ein "Joystick", und Input Overlay listet ihn nicht.
  # Positionell wie SNES: a=unten (B), b=rechts (A), x=links (Y), y=oben (X).
  # Bewusst NUR für OBS gesetzt (über den OBS-Wrapper), nicht global:
  # global würde Steam Input den Adapter schnappen und RetroArch nur noch
  # "Steam Virtual Gamepads" sehen.
  daemonbiteMapping = lib.concatStrings [
    "0300cb9d412300003680000001010000,DaemonBite SNES,"
    "a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,"
    "dpup:-a1,dpdown:+a1,dpleft:-a0,dpright:+a0,platform:Linux,"
  ];

  # wrapOBS übernimmt obsWrapperArguments der Plugins in den obs-Wrapper.
  # Nur passthru ändert sich -> kein Neubau des Plugins.
  input-overlay = pkgs.obs-studio-plugins.input-overlay.overrideAttrs (old: {
    passthru = (old.passthru or { }) // {
      obsWrapperArguments = [
        "--set SDL_GAMECONTROLLERCONFIG ${lib.escapeShellArg daemonbiteMapping}"
      ];
    };
  });
in
{
  programs.obs-studio = {
    enable = true;
    plugins = [ input-overlay ];
  };

  home.packages = [ pkgs.obs-cmd obs-overlay ];

  # SNES-Preset fürs Input Overlay (in OBS als Textur/Config auswählen)
  xdg.dataFile."obs-overlays/snes-pixel.png".source  = ./input-overlay/snes-pixel.png;
  xdg.dataFile."obs-overlays/snes-pixel.json".source = ./input-overlay/snes-pixel.json;
}
