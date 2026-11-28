from pathlib import Path
import re

Import("env")


def firmware_version():
    version_path = Path(env.subst("$PROJECT_DIR")) / "VERSION"
    version = version_path.read_text(encoding="utf-8").strip()
    return version[1:] if version.startswith("v") else version


def patch_snapclient_version(source=None, target=None, env=None):
    # The upstream Snapclient library hard-codes the hello version Snapserver sees.
    # It also writes a burst of silence on every server-settings update, because
    # settings handling calls setMute() even when only volume changed.
    # Finally, its message-body reader waits forever if TCP closes after a header
    # but before the advertised body is complete. Patch that wait so the normal
    # fast-loop state machine can close the stale socket and reconnect. And it
    # never forwards the FLAC codec header to the decoder (see below).
    libdeps_dir = Path(env.subst("$PROJECT_LIBDEPS_DIR"))
    processor_path = (
        libdeps_dir
        / env.subst("$PIOENV")
        / "snapclient"
        / "src"
        / "api"
        / "SnapProcessor.h"
    )

    if not processor_path.exists():
        print(f"[snapclient-version] {processor_path} not found yet")
        return

    version = firmware_version()
    text = processor_path.read_text(encoding="utf-8")
    patched = re.sub(
        r'hello_message\.version\s*=\s*"[^"]+";',
        f'hello_message.version = "{version}";',
        text,
        count=1,
    )

    if patched == text and f'hello_message.version = "{version}";' not in text:
        raise RuntimeError("Snapclient hello_message.version assignment not found")

    old_settings = """    // set volume
    if (header_received) {
      setMute(server_settings_message.muted);
    }
    setVolume(0.01f * server_settings_message.volume);

    if (server_settings_message.muted != client_state_muted) {
      client_state_muted = server_settings_message.muted;
    }
"""
    new_settings = """    // set mute only when it changes; setMute() writes silence in this
    // library, so calling it for volume-only updates causes an audible dropout.
    if (header_received && server_settings_message.muted != client_state_muted) {
      setMute(server_settings_message.muted);
      client_state_muted = server_settings_message.muted;
    }
    setVolume(0.01f * server_settings_message.volume);
"""
    if old_settings in patched:
        patched = patched.replace(old_settings, new_settings, 1)
    elif new_settings not in patched:
        raise RuntimeError("Snapclient server settings volume block not found")

    old_read_data = """    while (p_client->available() < base_message.size)
      delay(10);
    size = p_client->readBytes(&(send_receive_buffer[0]), base_message.size);
    return true;
"""
    new_read_data = """    const uint32_t body_wait_started_ms = millis();
    while (p_client->available() < base_message.size) {
      const bool body_wait_timed_out =
          (millis() - body_wait_started_ms) >=
          (static_cast<uint32_t>(CONFIG_CLIENT_TIMEOUT_SEC) * 1000U);
      if (!p_client->connected() || body_wait_timed_out) {
        ESP_LOGW(TAG, "Incomplete message body: %d/%u bytes; reconnecting",
                 p_client->available(),
                 static_cast<unsigned>(base_message.size));
        p_client->stop();
        return false;
      }
      delay(10);
    }
    size = p_client->readBytes(&(send_receive_buffer[0]), base_message.size);
    if (size != static_cast<int>(base_message.size)) {
      ESP_LOGW(TAG, "Short message body: %d/%u bytes; reconnecting", size,
               static_cast<unsigned>(base_message.size));
      p_client->stop();
      return false;
    }
    return true;
"""
    if old_read_data in patched:
        patched = patched.replace(old_read_data, new_read_data, 1)
    elif new_read_data not in patched:
        raise RuntimeError("Snapclient message body wait block not found")

    # FLAC (and Ogg) codec headers carry the stream header ("fLaC" +
    # STREAMINFO); the decoder cannot start without it, but upstream leaves the
    # write commented out.
    old_ext_header = """    //p_snap_output->audioWrite((const uint8_t*)start, size);"""
    new_ext_header = """    p_snap_output->audioWrite((const uint8_t*)start, size);"""
    if old_ext_header in patched:
        patched = patched.replace(old_ext_header, new_ext_header, 1)
    elif new_ext_header not in patched:
        raise RuntimeError("Snapclient FLAC codec header write not found")

    if patched == text:
        return

    processor_path.write_text(patched, encoding="utf-8")
    print(
        f"[snapclient-version] patched Snapserver client version={version} "
        "volume-only mute handling, incomplete-message reconnect and FLAC codec header"
    )


patch_snapclient_version(env=env)
env.AddPreAction("$BUILD_DIR/src/snapclient_mode.cpp.o", patch_snapclient_version)
