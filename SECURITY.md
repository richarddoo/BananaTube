# Security policy

BananaTube is a hobby project that streams YouTube on a handheld games console. It handles an optional
Google refresh token for account features, so security and privacy reports are welcome.

## Reporting a vulnerability

Please **do not open a public issue with exploit details or any account data**. Instead, use GitHub's
private vulnerability reporting on this repository (**Security → Report a vulnerability**), or open a
minimal public issue asking for a private contact channel.

Include the BananaTube version (Settings › Updates), what an attacker could do, and steps to reproduce.
Never include a real `account.conf`, refresh token, or personal logs.

## Scope and useful references

- The pre-release audit, fixed findings, residual risks and privacy notes are in
  [docs/SECURITY_AUDIT.md](docs/SECURITY_AUDIT.md).
- Bundled third-party components (libmpv/FFmpeg, yt-dlp, QuickJS, libcurl) should also be reported upstream.
- `account.conf` is plaintext on BananaOS's exFAT `/data` partition and is not protected from other
  processes on the device. Sign out before giving the handheld to someone else; this is documented in
  the audit (R-01) and the README.
