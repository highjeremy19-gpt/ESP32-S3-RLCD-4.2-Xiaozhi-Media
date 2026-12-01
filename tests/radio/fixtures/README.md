These fixtures contain a generated 440 Hz sine wave, with no recorded or third-party audio.

Generated with local FFmpeg 8.1.1:

```powershell
ffmpeg -v error -f lavfi -i sine=frequency=440:sample_rate=44100:duration=1.25 -ac 2 -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 -y tone-128.mp3
ffmpeg -v error -f lavfi -i sine=frequency=440:sample_rate=44100:duration=1.25 -ac 2 -c:a aac -b:a 96k -f adts -y tone-96.aac
```

The host test checks whole-block and byte-by-byte bitrate parsing. It does not decode or assess audio fidelity.
