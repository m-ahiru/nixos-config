{ config, pkgs, lib, ... }:
let
  scripts = "/etc/nixos/config/programs/zsh/Scripts";

  # Nautilus-Script: führt cmd pro Datei aus und schiebt das Original
  # nur dann in den Papierkorb, wenn cmd erfolgreich war (Exit 0).
  mkScript = cmd: args: {
    executable = true;
    text = ''
      #!/usr/bin/env bash
      export PATH="${pkgs.ffmpeg}/bin:$PATH"
      IFS=$'\n'
      for f in $NAUTILUS_SCRIPT_SELECTED_FILE_PATHS; do
        if ${cmd} "$f" ${args} </dev/null; then
          ${pkgs.glib}/bin/gio trash "$f"
        else
          ${pkgs.libnotify}/bin/notify-send "Nautilus-Script fehlgeschlagen" "$(basename "$f") – Original bleibt erhalten"
        fi
      done
    '';
  };
in
{
  home.packages = with pkgs; [ nautilus ffmpeg ];

  home.file.".local/share/nautilus/scripts/Compress 15MB" =
    mkScript "${scripts}/resize_video.sh" "15";

  home.file.".local/share/nautilus/scripts/Compress 25MB" =
    mkScript "${scripts}/resize_video.sh" "";

  home.file.".local/share/nautilus/scripts/Crop 4:3" =
    mkScript "${scripts}/crop43.sh" "";

  home.file.".local/share/nautilus/scripts/Crop 4:3 + Compress 15MB" =
    mkScript "${scripts}/crop43_resize.sh" "15";
}
