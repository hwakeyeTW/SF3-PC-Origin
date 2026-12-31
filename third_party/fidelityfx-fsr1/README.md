# AMD FidelityFX Super Resolution 1.0

The two unmodified upstream MIT-licensed headers, already present in the prior
local algorithm research, are from https://github.com/GPUOpen-Effects/FidelityFX-FSR
(`ffx-fsr`, header version 1.20210629). SHA-256 (exact input LF bytes):

* `ffx_a.h` `f60e2722fcd13989523b9164d776ab382b3692791767f3bf8bb19967f763f3fb`
* `ffx_fsr1.h` `6e303720a8042f264f4e5aa9bb8aecbc1ccc362db0a22f5deeabd2815fe7129b`

See LICENSE.txt. The existing package license file contains these notices
without adding a new required updater-managed path. No SDK, DLL, image, CLI or
other dependency is included. The product adapter uses the scalar SM5
EASU/RCAS functions and the original CPU constant setup.
