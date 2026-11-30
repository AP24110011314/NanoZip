# Deploying NanoZip on AWS EC2

NanoZip ships with a multi-stage Ubuntu 24.04 [`Dockerfile`](../Dockerfile), [`compose.yaml`](../compose.yaml), and [`deploy/Caddyfile`](../deploy/Caddyfile) configured for AWS EC2 (and AWS ECS on EC2).

---

## Option 1: Docker Compose on an Ubuntu 24.04 EC2 Instance (Recommended)

### 1. Launch EC2 Instance
- **AMI**: Ubuntu Server 24.04 LTS (`x86_64` or `arm64`)
- **Instance type**: `t3.small` (2 GiB RAM) or larger recommended.
  - If using `t2.micro` or `t3.micro` (1 GiB RAM), add a 2 GiB swap file before building so C++ LTO linking (`ld`/`lto1`) does not run out of memory:
    ```bash
    sudo fallocate -l 2G /swapfile
    sudo chmod 600 /swapfile
    sudo mkswap /swapfile
    sudo swapon /swapfile
    echo '/swapfile none swap sw 0 0' | sudo tee -a /etc/fstab
    ```
- **Root volume**: 15–20 GiB `gp3` (accommodates uploads up to `NANOZIP_MAX_UPLOAD_MB=512` plus build cache).
- **Security Group inbound rules**:
  - `22` (TCP): SSH from your IP
  - `80` (TCP): `0.0.0.0/0` (HTTP and Let's Encrypt ACME challenge)
  - `443` (TCP): `0.0.0.0/0` (HTTPS)
  - Leave port `8080` **closed** to the internet; Caddy proxies internally over the Docker network.

### 2. Install Docker on EC2
```bash
sudo apt-get update
sudo apt-get install -y docker.io docker-compose-plugin git
sudo systemctl enable --now docker
sudo usermod -aG docker "$USER"
```
Log out and back in (or run `newgrp docker`) so your shell picks up Docker group permissions.

### 3. Clone & Configure
```bash
git clone https://github.com/AP24110011314/NanoZip.git
cd NanoZip
cp .env.ec2.example .env
```

Edit `.env`:
- **Testing with raw EC2 IP/DNS (plain HTTP)**: keep `NANOZIP_SITE_ADDRESS=:80` (do not enter sensitive passwords without HTTPS).
- **Production with a domain (`A` record pointing to the EC2 Public IP)**: set `NANOZIP_SITE_ADDRESS=nanozip.example.com` — Caddy automatically provisions Let's Encrypt TLS on port `443` and redirects `80` -> `443`.

### 4. Build & Start
```bash
docker compose up -d --build
docker compose ps
```

Verify health locally on the EC2 host or from your browser:
```bash
docker compose exec nanozip curl -fsS http://127.0.0.1:8080/api/v1/health
```
To update after pulling new commits:
```bash
git pull origin main
docker compose up -d --build
```

---

## Option 2: AWS ECS (EC2 Launch Type) + Application Load Balancer

If deploying the container image to **ECS on EC2** behind an **ALB**:

1. **Build & push to ECR**:
   ```bash
   docker build -t nanozip:latest .
   ```
2. **Task Definition**:
   - Container port: `8080`
   - Environment variables:
     - `NANOZIP_HOST=0.0.0.0`
     - `NANOZIP_PORT=8080`
     - `NANOZIP_HOME=/data`
     - `NANOZIP_TRUST_PROXY=true`
   - Mount an EBS/host volume to `/data` if you want History preserved across task restarts.
3. **Service & ALB configuration**:
   - Set **Desired Count = `1`** (or enable ALB Target Group sticky sessions), because `JobManager` stores active jobs in memory and temp files on local container disk (`/data`), so `POST /api/v1/compress`, SSE `/events`, and `/download` must reach the same task.
   - Set Target Group **Health check path** to `/api/v1/health` (`200`).
   - Increase ALB **Idle timeout** above `60` seconds if long jobs keep SSE `/events` connections open.
   - Terminate TLS (`HTTPS:443`) on the ALB listener with an ACM certificate forwarding to target port `8080`.
