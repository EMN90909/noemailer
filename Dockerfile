FROM python:3.12-slim
ENV PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
WORKDIR /app
COPY pyproject.toml README.md LICENSE LICENSE-MIT LICENSE-APACHE ./
COPY runtime/ runtime/
RUN python -m pip install --no-cache-dir '.[dkim]' \
    && groupadd --gid 10001 noemailer \
    && useradd --uid 10001 --gid 10001 --no-create-home noemailer \
    && install -d -o 10001 -g 10001 -m 0700 /data
USER 10001:10001
EXPOSE 8780 8765 2525
ENTRYPOINT ["noemailer-py"]
CMD ["api","--host","0.0.0.0","--trusted-proxy"]
