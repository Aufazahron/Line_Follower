FROM nginx:1.27-alpine
RUN apk add --no-cache openssl
COPY nginx.conf /etc/nginx/conf.d/default.conf
COPY 40-gen-cert.sh /docker-entrypoint.d/40-gen-cert.sh
RUN sed -i 's/\r$//' /docker-entrypoint.d/40-gen-cert.sh && chmod +x /docker-entrypoint.d/40-gen-cert.sh
COPY index.html style.css app.js gamepad.js /usr/share/nginx/html/
