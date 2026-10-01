# Redactor Cloud IDE Infrastructure

This directory contains the virtualization groundwork for deploying Redactor as a multi-tenant Cloud IDE. 

As outlined in the `doc/server-prd.md`, the backend daemon (`redactor --serve`) is intentionally designed to bind to a single workspace root. This ensures that sandboxing is handled safely by the container deployment layer, rather than attempting to enforce secure multi-user chroots from within the C++ codebase itself.

## How it works

1. **Docker Containerization**: The `Dockerfile` compiles the `redactor` binary with all its SDL3 headless dependencies and starts the daemon listening on port 9000, locked to the `/workspace` directory.
2. **Virtualization**: Each user gets their own ephemeral or persistent Docker container. This creates a hard virtualization boundary—each user operates in their own safe space.
3. **Multi-tenancy**: You can use tools like Kubernetes or a simple `docker-compose.yml` (provided as an example) to spawn multiple isolated instances and map them to different ports or reverse-proxied domains.

## Quickstart

Run the example docker-compose which spins up isolated IDE instances for two users:

```bash
cd cloud
docker-compose up -d
```

- **User 1** will be accessible via WebSockets on `ws://localhost:9001` with their own isolated persistent volume.
- **User 2** will be accessible via WebSockets on `ws://localhost:9002` with a separate isolated persistent volume.

## Next Steps for Production

To scale this into a full Cloud IDE platform:
1. **Reverse Proxying**: Set up an NGINX or Traefik proxy to route traffic based on JWT tokens or subdomains (e.g., `user1.redactor-cloud.com` -> container 1).
2. **On-Demand Spawning**: Write a simple control-plane server (e.g., Node.js or Go) that listens for a user login and dynamically spins up a new Docker container for them using the Docker Engine API.
3. **Authentication**: The daemon currently supports token-based authentication (originally used by the ClaudeBridge lockfile). You will need to inject unique secure tokens into each container via environment variables and pass those tokens to the frontend client.
