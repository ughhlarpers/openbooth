FROM node:24-alpine
WORKDIR /service
COPY package.json server.mjs config.mjs ./
COPY vendor ./vendor
ENV HOST=0.0.0.0 PORT=8787 NODE_ENV=production
USER node
EXPOSE 8787
CMD ["node", "server.mjs"]
