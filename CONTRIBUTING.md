# Contributing to MMRL

MMRL is in early development. Open an issue for a new site adapter or an API change before starting a large pull request.

1. Fork the repository and create a branch.
2. Keep each pull request focused. Explain the problem, what changed, and what you checked.
3. For adapter changes, add a small synthetic or redistribution-approved fixture and an expected result. Do not include browser cookies, credentials, personal data, private URLs, or copied site content without permission.

Keep the public header usable from both C and C++. Adapter scripts should return media candidates through the host API and should not implement their own network or file access. Do not post security vulnerabilities in public issues; see [Security](SECURITY.md).

Contributions submitted for inclusion are accepted under the repository's [MIT license](LICENSE).
