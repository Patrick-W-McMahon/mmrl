# Architecture

The following diagram describes the planned library, not a shipping implementation.

```mermaid
flowchart TB
    A["Host application<br/>Chooses adapters and handles results"]
    B["Public C API<br/>Configuration, discovery and status"]
    C["Native C++ core<br/>Routing, transport, limits and result validation"]
    D["Site adapters<br/>Trusted Lua rules"]
    E["Generic discovery<br/>Direct media and standard streams"]
    A --> B --> C
    C --> D
    C --> E
```

- **Host application:** chooses static or shared linking, supplies a trusted adapter path, and owns the download or conversion workflow.
- **Public C API:** defines the common configuration, result and lifetime rules for C and C++ callers.
- **Native core:** matches the parsed hostname, mediates network access, enforces limits, and checks results before returning them.
- **Lua adapters:** interpret responses for known sites without direct access to the file system, shell, or browser session.
- **Generic discovery:** handles eligible direct media and standard streams when no site adapter applies. It does not bypass access controls or DRM.

The first tests will use local fixtures. Live site checks and the exact API contract will be documented as they are implemented.
