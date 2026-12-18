CREATE ROLE rowan_dev LOGIN SUPERUSER PASSWORD 'rowan_dev';
CREATE DATABASE rowan_test;
\connect rowan_test
CREATE TABLE customers (id serial PRIMARY KEY, name text NOT NULL, email text);
INSERT INTO customers (name, email)
SELECT 'Customer ' || g, CASE WHEN g % 7 = 0 THEN NULL ELSE 'c' || g || '@example.com' END
FROM generate_series(1, 48000) g;

CREATE TABLE orders (
    id bigint PRIMARY KEY,
    customer_id int NOT NULL,
    status text NOT NULL,
    total numeric(10,2),
    paid boolean NOT NULL,
    note text,
    created_at timestamptz NOT NULL
);
INSERT INTO orders
SELECT g, 1 + g % 48000,
       (ARRAY['paid','shipped','refunded','pending'])[1 + g % 4],
       CASE WHEN g % 50 = 0 THEN NULL ELSE round((random() * 500)::numeric, 2) END,
       g % 3 <> 0,
       CASE WHEN g % 11 = 0 THEN NULL ELSE 'note ' || g END,
       now() - (g || ' seconds')::interval
FROM generate_series(1, 5000000) g;
CREATE INDEX orders_status_id ON orders (status, id);

CREATE TABLE audit_log (at timestamptz, message text);
INSERT INTO audit_log SELECT now(), 'event ' || g FROM generate_series(1, 2500) g;

CREATE SCHEMA billing;
CREATE TABLE billing.invoices (id int PRIMARY KEY, amount numeric(10,2));
INSERT INTO billing.invoices SELECT g, g * 1.5 FROM generate_series(1, 310) g;

CREATE VIEW daily_sales AS SELECT status, count(*) FROM orders WHERE id < 1000 GROUP BY status;
CREATE VIEW slow_view AS SELECT pg_sleep(30)::text AS slept;
ANALYZE;
