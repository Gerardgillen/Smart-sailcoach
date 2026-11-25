# Node-RED for the coach's Azure VM, with Dashboard 2 and the coach settings.
FROM nodered/node-red:4.0.9

RUN npm install --unsafe-perm --no-update-notifier --no-fund --omit=dev \
        @flowfuse/node-red-dashboard@1.33.0

COPY node-red/settings.js /usr/src/node-red/coach-settings.js
